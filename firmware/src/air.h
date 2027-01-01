// 공기 상태: 미세먼지 센서(PMS5003)의 데이터를 읽고 등급을 매깁니다.
#pragma once
#include <stdint.h>

// 32바이트 묶음: 42 4D, 길이 28, 값 13개, 합계
class PmsParser {
 public:
  uint16_t pm25 = 0, pm10 = 0;
  // 온전한 묶음이 끝날 때만 true
  bool feed(uint8_t b) {
    if (n_ == 0 && b != 0x42) return false;
    if (n_ == 1 && b != 0x4D) { n_ = (b == 0x42); return false; }
    buf_[n_++] = b;
    if (n_ < 32) return false;
    n_ = 0;
    uint16_t sum = 0;
    for (int i = 0; i < 30; i++) sum += buf_[i];
    if (at(2) != 28 || sum != at(30)) return false;
    pm25 = at(12);  // 대기 환경 기준 값
    pm10 = at(14);
    return true;
  }

 private:
  uint16_t at(int i) const { return (uint16_t)(buf_[i] << 8 | buf_[i + 1]); }
  uint8_t buf_[32] = {}, n_ = 0;
};

// 국내 미세먼지 예보 등급: 0 좋음, 1 보통, 2 나쁨, 3 매우 나쁨
inline uint8_t gradePm25(uint16_t v) { return v <= 15 ? 0 : v <= 35 ? 1 : v <= 75 ? 2 : 3; }
inline uint8_t gradePm10(uint16_t v) { return v <= 30 ? 0 : v <= 80 ? 1 : v <= 150 ? 2 : 3; }
// VOC 지수는 최근 하루 평균이 100인 상대값입니다. 농도(ppm)가 아닙니다.
inline uint8_t gradeVoc(int v) { return v <= 150 ? 0 : v <= 250 ? 1 : v <= 400 ? 2 : 3; }

inline uint8_t crc8(const uint8_t* d, int n) {
  uint8_t c = 0xFF;
  while (n--) { c ^= *d++; for (int i = 0; i < 8; i++) c = c & 0x80 ? c << 1 ^ 0x31 : c << 1; }
  return c;
}
