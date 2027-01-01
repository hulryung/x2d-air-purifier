// PC에서 실행: g++ -std=c++17 -I src -I <ArduinoJson>/src test/test_logic.cpp -o /tmp/t && /tmp/t
#include <cstdio>
#include <fstream>
#include <sstream>
#include "air.h"
#include "report.h"
static int bad = 0, n = 0;
#define CHECK(c) do { n++; if (!(c)) { bad++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
constexpr uint32_t S = 1000, M = 60 * S;

struct Rig {
  Purifier p; Inputs in; uint32_t now; uint8_t fan = 0; bool talking = true;
  explicit Rig(uint32_t start = 5000) : now(start) {}
  void say(const char* s, float bed = 60) { in.job = jobFrom(s); in.bedTarget = bed; in.heard = true; in.heardAt = now; }
  void run(uint32_t ms) { for (uint32_t e = now + ms; now != e; ) { now += S; if (talking && in.heard) in.heardAt = now; fan = p.update(now, in); in.press = false; } }
  void press() { in.press = true; run(S); }
  void heat(float to, uint32_t ms) { const float a = in.probe; for (uint32_t i = 1; i <= ms / S; i++) { in.probe = a + (to - a) * i * S / ms; run(S); } }
};

int main() {
  { // 기본: 시작, 종료, 정확히 5분 뒤 꺼짐
    Rig r; r.say("IDLE"); r.run(M); CHECK(r.fan == 0);
    r.say("PREPARE"); r.run(S); CHECK(r.fan == FAN_COOL);
    r.say("RUNNING"); r.run(60 * M); CHECK(r.fan == FAN_COOL);
    r.say("PAUSE"); r.run(20 * M); CHECK(r.fan == FAN_COOL);
    r.say("FINISH"); r.run(S); CHECK(r.fan == FAN_PURGE && r.p.mode() == Mode::Purge);
    r.run(5 * M - S); CHECK(r.fan == FAN_PURGE);
    r.run(S); CHECK(r.fan == 0 && r.p.mode() == Mode::Off);
    r.run(60 * M); CHECK(r.fan == 0);
  }
  for (const char* end : {"FAILED", "IDLE"}) { Rig r; r.say("RUNNING"); r.run(M); r.say(end); r.run(S); CHECK(r.p.mode() == Mode::Purge); }
  { Rig r; r.say("FINISH"); r.run(M); CHECK(r.fan == 0); }  // 끝난 출력을 부팅 뒤에 들어도 돌지 않음
  { // ABS는 약하게, 중간에 베드가 식어도 유지, 다음 PLA는 원래대로
    Rig r; r.say("PREPARE", 0); r.run(S); r.say("RUNNING", 100); r.run(M); CHECK(r.fan == FAN_HOT);
    r.say("RUNNING", 0); r.run(M); CHECK(r.fan == FAN_HOT);
    r.say("FINISH", 0); r.run(M); CHECK(r.fan == FAN_PURGE);
    r.say("RUNNING", 55); r.run(S); CHECK(r.fan == FAN_COOL);  // 5분 안에 새 출력
    r.say("FINISH", 0); r.run(5 * M + S); CHECK(r.fan == 0);
  }
  { // 버튼: 수동 30분, 출력 중 끄면 그 출력만 꺼 둠
    Rig r; r.say("IDLE"); r.run(S); r.press(); CHECK(r.p.mode() == Mode::Manual); r.run(30 * M); CHECK(r.fan == 0);
    r.say("RUNNING"); r.run(M); r.press(); CHECK(r.fan == 0); r.run(30 * M); CHECK(r.fan == 0);
    r.say("FINISH"); r.run(M); CHECK(r.fan == 0);
    r.say("RUNNING"); r.run(S); CHECK(r.fan == FAN_COOL);
  }
  { // millis()가 49일 뒤 0으로 돌아가도 5분이 맞음
    Rig r(0xFFFFFFFFu - 2 * M - (0xFFFFFFFFu % S)); r.say("RUNNING"); r.run(M); r.say("FINISH"); r.run(5 * M); CHECK(r.fan == FAN_PURGE); r.run(2 * S); CHECK(r.fan == 0);
  }
  { // Wi-Fi 없이 온도만: 22 -> 36도 출력, 종료 뒤 식음
    Rig r; r.in.probe = 22; r.run(10 * M); CHECK(r.fan == 0);
    r.heat(36, 15 * M); CHECK(r.fan == FAN_COOL); r.run(120 * M); CHECK(r.fan == FAN_COOL);
    r.heat(30, 12 * M); CHECK(r.p.mode() == Mode::Purge || r.p.mode() == Mode::Off);
    r.heat(22, 30 * M); CHECK(r.fan == 0);
    r.run(60 * M); CHECK(r.fan == 0);
    r.heat(36, 15 * M); CHECK(r.fan == FAN_COOL);  // 다음 출력도 감지
  }
  { // 방이 하루 동안 천천히 더워지는 것은 출력이 아님
    Rig r; r.in.probe = 20; r.run(M); r.heat(28, 8 * 60 * M); CHECK(r.fan == 0);
  }
  { // 잠깐 문을 열어 온도가 떨어졌다 돌아오면 계속 돎
    Rig r; r.in.probe = 22; r.run(M); r.heat(40, 15 * M); r.heat(34, M); r.heat(40, M); r.run(10 * M); CHECK(r.p.mode() == Mode::Run);
  }
  { // 출력 중 공유기가 꺼짐: 온도로 이어받고, 식으면 종료
    Rig r; r.in.probe = 22; r.say("RUNNING"); r.run(M); r.heat(38, 15 * M); r.talking = false; r.run(30 * M);
    CHECK(!r.p.linked()); CHECK(r.p.mode() == Mode::Run); r.heat(30, 10 * M); r.run(6 * M); CHECK(r.fan == 0);
  }
  { // 온도가 오르기 전에 연결이 끊김 (시작 직후): 마지막 상태를 믿고 계속
    Rig r; r.in.probe = 22; r.say("RUNNING"); r.run(M); r.talking = false; r.run(4 * M); CHECK(r.p.mode() == Mode::Run);
    r.heat(36, 15 * M); r.run(60 * M); CHECK(r.p.mode() == Mode::Run); r.heat(28, 10 * M); r.run(6 * M); CHECK(r.fan == 0);
  }
  { // 센서도 없이 끊김: 한 시간 더 돌고 5분 뒤 종료
    Rig r; r.say("RUNNING"); r.run(M); r.talking = false; r.run(50 * M); CHECK(r.p.mode() == Mode::Run); r.run(16 * M); CHECK(r.fan == 0);
  }
  { // 연결되어 있으면 온도가 높아도 프린터 말을 따름 (히터로 건조 중 등)
    Rig r; r.in.probe = 22; r.say("IDLE"); r.run(M); r.heat(45, 15 * M); CHECK(r.fan == 0);
  }
  { // 과열: 한 번 튄 값은 무시, 이어지면 끄고 식어도 다시 켜지 않음
    Rig r; r.in.probe = 40; r.say("RUNNING"); r.run(M); CHECK(r.fan == FAN_COOL);
    r.in.probe = 90; r.run(S); r.in.probe = 40; r.run(5 * S); CHECK(r.fan == FAN_COOL);
    r.in.probe = 90; r.run(10 * S); CHECK(r.fan == 0 && r.p.mode() == Mode::Overheat);
    r.in.probe = 30; r.run(10 * M); CHECK(r.fan == 0); r.press(); CHECK(r.fan == 0);
    r.in.probe = NAN; r.run(M); CHECK(r.fan == 0);
  }
  { // X2D가 챔버를 65도로 데워도 과열로 보지 않고, 뜨거운 동안은 약하게 돎
    Rig r; r.in.probe = 25; r.say("RUNNING", 60); r.run(M); r.heat(65, 20 * M); CHECK(r.p.mode() == Mode::Run && r.fan == FAN_HOT);
    r.say("FINISH", 0); r.run(M); CHECK(r.p.mode() == Mode::Purge && r.fan == FAN_HOT);
    r.in.probe = 40; r.run(S); CHECK(r.fan == FAN_PURGE);
  }
  { // 끈 상태는 뜨거워도 켜지지 않음
    Rig r; r.in.probe = 60; r.say("IDLE"); r.run(M); CHECK(r.fan == 0);
  }
  { // 실제 X2D가 보낸 전체 상태
    std::ifstream f("test/data/x2d_sample.json"); std::stringstream ss; ss << f.rdbuf(); std::string all = ss.str();
    JsonDocument d; CHECK(!deserializeJson(d, all)); std::string msg; serializeJson(d["pushall"], msg);
    Report rep; const char* p = msg.c_str(); CHECK(readReport(p, msg.size(), rep));
    printf("X2D sample: %zu bytes, bed %.0f, chamber %d\n", msg.size(), rep.bedTarget, rep.chamber);
    CHECK(rep.job == Job::Active && rep.bedTarget == 70 && rep.chamber == 38);
    std::string part = R"({"print":{"command":"push_status","nozzle_temper":219.5}})"; p = part.c_str();
    CHECK(readReport(p, part.size(), rep) && rep.job == Job::Active && rep.bedTarget == 70);  // 일부만 와도 유지
    part = R"({"print":{"gcode_state":"FINISH"}})"; p = part.c_str(); CHECK(readReport(p, part.size(), rep) && rep.job == Job::Idle);
    part = "garbage"; p = part.c_str(); CHECK(!readReport(p, part.size(), rep));
  }
  { // 미세먼지 센서: 잡음 뒤 정상 묶음, 합계가 틀린 묶음은 버림
    uint8_t f[32] = {0x42, 0x4D, 0, 28}; f[12] = 1; f[13] = 4; f[15] = 90; uint16_t sum = 0; for (int i = 0; i < 30; i++) sum += f[i]; f[30] = sum >> 8; f[31] = sum;
    PmsParser p; int got = 0; for (uint8_t b : {0x00, 0x42, 0x42}) got += p.feed(b); for (int i = 1; i < 32; i++) got += p.feed(f[i]);
    CHECK(got == 1 && p.pm25 == 260 && p.pm10 == 90);
    f[13]++; got = 0; for (uint8_t b : f) got += p.feed(b); CHECK(got == 0 && p.pm25 == 260);
    CHECK(gradePm25(15) == 0 && gradePm25(16) == 1 && gradePm25(36) == 2 && gradePm25(76) == 3);
    const uint8_t beef[] = {0xBE, 0xEF}, half[] = {0x80, 0x00}, temp[] = {0x66, 0x66}; CHECK(crc8(beef, 2) == 0x92 && crc8(half, 2) == 0xA2 && crc8(temp, 2) == 0x93);
  }
  printf("%d checks, %d failed\n", n, bad);
  return bad != 0;
}
