// 팬을 언제, 얼마나 돌릴지 정합니다. 하드웨어 코드가 없어서 PC에서 그대로 테스트합니다.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "config.h"

enum class Job : uint8_t { Unknown, Idle, Active };
enum class Mode : uint8_t { Off, Run, Purge, Manual, Overheat };

inline Job jobFrom(const char* s) {
  if (!s || !*s) return Job::Unknown;
  if (!strcmp(s, "PREPARE") || !strcmp(s, "RUNNING") || !strcmp(s, "PAUSE")) return Job::Active;
  if (!strcmp(s, "IDLE") || !strcmp(s, "FINISH") || !strcmp(s, "FAILED")) return Job::Idle;
  return Job::Unknown;  // SLICING, INIT, OFFLINE 등은 판단을 바꾸지 않습니다
}

// 챔버 배기구 온도만으로 출력 중인지 추정합니다.
class TempDetector {
 public:
  bool active() const { return active_; }
  void update(uint32_t now, float t) {
    if (isnan(t)) { seen_ = false; active_ = false; return; }
    if (!seen_) { seen_ = true; base_ = t; last_ = now; active_ = false; return; }
    const uint32_t dt = now - last_;
    last_ = now;
    if (!active_) {
      if (t < base_) base_ = t;
      else base_ += (t - base_) * fminf(1.0f, (float)dt / BASE_TAU_MS);
      if (t - base_ >= TEMP_RISE_C) { active_ = true; peak_ = t; falling_ = false; }
      return;
    }
    if (t > peak_) peak_ = t;
    if (t <= peak_ - TEMP_FALL_C) {
      if (!falling_) { falling_ = true; fallAt_ = now; }
      if (now - fallAt_ >= TEMP_FALL_MS) { active_ = false; base_ = t; }
    } else {
      falling_ = false;
    }
  }

 private:
  bool seen_ = false, active_ = false, falling_ = false;
  float base_ = 0, peak_ = 0;
  uint32_t last_ = 0, fallAt_ = 0;
};

struct Inputs {
  Job job = Job::Unknown;     // 프린터가 마지막으로 알린 상태
  bool heard = false;         // 부팅 뒤 한 번이라도 상태를 받았는지
  uint32_t heardAt = 0;       // 마지막 메시지 시각
  float bedTarget = 0;
  float probe = NAN;          // 챔버 배기구 온도, 센서가 없으면 NAN
  bool press = false;         // 이번에 버튼을 짧게 눌렀는지
};

class Purifier {
 public:
  Mode mode() const { return mode_; }
  bool linked() const { return linked_; }
  uint32_t purgeLeft(uint32_t now) const { return mode_ == Mode::Purge ? PURGE_MS - (now - since_) : 0; }

  // 팬 속도(%)를 돌려줍니다.
  uint8_t update(uint32_t now, const Inputs& in) {
    // 배기구가 비정상으로 뜨거우면 바로 끄고, 전원을 뺐다 꽂을 때까지 다시 켜지 않습니다.
    if (isnan(in.probe) || in.probe < OVERHEAT_C) tooHot_ = false;
    else if (!tooHot_) { tooHot_ = true; hotAt_ = now; }
    else if (now - hotAt_ >= OVERHEAT_MS) mode_ = Mode::Overheat;
    if (mode_ == Mode::Overheat) return 0;

    linked_ = in.heard && in.job != Job::Unknown && now - in.heardAt < STALE_MS;
    const bool wasWarm = temp_.active();
    temp_.update(now, in.probe);
    if (linked_) cooled_ = false;
    else if (wasWarm && !temp_.active()) cooled_ = true;
    const bool working = isWorking(now, in);

    if (working && in.job == Job::Active && in.bedTarget >= HOT_BED_C) hot_ = true;
    if (!working) muted_ = false;

    if (in.press) {
      if (mode_ == Mode::Off) enter(Mode::Manual, now);
      else { muted_ = working; enter(Mode::Off, now); }
    } else if (working && !muted_) {
      if (mode_ != Mode::Run) enter(Mode::Run, now);
    } else if (mode_ == Mode::Run) {
      enter(Mode::Purge, now);
    } else if (mode_ == Mode::Purge && now - since_ >= PURGE_MS) {
      enter(Mode::Off, now);
    } else if (mode_ == Mode::Manual && now - since_ >= MANUAL_MS) {
      enter(Mode::Off, now);
    }
    if (!working) hot_ = false;

    if (mode_ != Mode::Off && in.probe >= WARM_C) return FAN_HOT;  // NAN이면 거짓
    switch (mode_) {
      case Mode::Run: return hot_ ? FAN_HOT : FAN_COOL;
      case Mode::Purge:
      case Mode::Manual: return FAN_PURGE;
      default: return 0;
    }
  }

 private:
  bool isWorking(uint32_t now, const Inputs& in) const {
    if (linked_) return in.job == Job::Active;
    if (temp_.active()) return true;
    // 출력 중에 연결이 끊겼으면, 식은 것을 확인하거나 한도가 될 때까지 출력 중으로 봅니다.
    return !cooled_ && in.heard && in.job == Job::Active && now - in.heardAt < BLIND_MS;
  }
  void enter(Mode m, uint32_t now) { mode_ = m; since_ = now; }

  TempDetector temp_;
  Mode mode_ = Mode::Off;
  uint32_t since_ = 0;
  bool linked_ = false, hot_ = false, muted_ = false, cooled_ = false, tooHot_ = false;
  uint32_t hotAt_ = 0;
};
