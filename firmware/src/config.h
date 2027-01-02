// 바꿔 볼 만한 값은 모두 이 파일에 있습니다.
#pragma once
#include <stdint.h>

// ---- 핀 (hardware 폴더의 제어 보드, ESP32-C3-WROOM-02) ----
constexpr int PIN_FAN_PWM = 4;    // MMBT3904 베이스(1k)로. 트랜지스터가 신호를 뒤집습니다
constexpr int PIN_FAN_TACH = 5;   // 팬 3번 선, 3.3V로 10k 풀업
constexpr int PIN_PROBE = 6;      // DS18B20 데이터, 3.3V로 4.7k 풀업
constexpr int PIN_BUTTON = 7;     // 버튼, 반대쪽은 GND
constexpr int PIN_LED = 10;       // 앞면 LED (+), 220옴 직렬
constexpr int PIN_VBUS = 0;       // USB 전압을 100k와 22k로 나눈 값
constexpr int PIN_SDA = 1;        // 화면(0x3C)과 SGP40(0x59)
constexpr int PIN_SCL = 3;
constexpr int PIN_PMS_RX = 20;    // PMS5003의 TX(5번)에서 옵니다
constexpr int PIN_PMS_SET = 21;   // PMS5003의 SET(3번), LOW면 잠듭니다

// ---- 동작 ----
constexpr uint32_t PURGE_MS = 5UL * 60 * 1000;         // 출력이 끝난 뒤 더 도는 시간
constexpr uint32_t MANUAL_MS = 30UL * 60 * 1000;       // 버튼으로 켰을 때 도는 시간
// P14 Max 기준입니다. 분당 400~2800회 돌고, 3% 아래에서는 멈춥니다. 시끄러우면 FAN_COOL과 FAN_PURGE를 낮추세요.
constexpr uint8_t FAN_COOL = 70;    // % PLA, PETG, TPU 출력 중
constexpr uint8_t FAN_HOT = 27;     // % ABS, ASA, PC, PA 출력 중 (챔버 열을 덜 뺏도록)
constexpr uint8_t FAN_PURGE = 100;  // % 마지막 5분과 수동
constexpr float HOT_BED_C = 80;     // 베드 목표가 이 온도 이상이면 ABS 계열로 봅니다

// ---- 충전기 ----
// USB PD 충전기면 보드가 9V를 받고, 팬 전원 회로는 약 7V부터 켜집니다. 5V만 들어오면 팬은 돌지 않습니다.
constexpr uint32_t VBUS_OK_MV = 8000;

// ---- 과열 보호 (배기구 온도 센서가 있을 때) ----
constexpr float WARM_C = 50;        // 이 온도 이상이면 팬을 약하게 돌려 뜨거운 공기를 덜 빨아들입니다
constexpr float OVERHEAT_C = 80;    // X2D 챔버 최고 설정(65도)보다 훨씬 높으면 이상으로 보고 팬을 끕니다
constexpr uint32_t OVERHEAT_MS = 3000;                 // 잘못 읽은 값 하나로 멈추지 않도록

// ---- 보드가 멈췄을 때 ----
constexpr uint32_t WATCHDOG_MS = 30UL * 1000;          // 이만큼 응답이 없으면 스스로 다시 켜집니다
constexpr uint32_t RESET_HOLD_MS = 5000;               // 버튼을 이만큼 누르면 필터 사용 시간을 0으로

// ---- 프린터와 연결이 끊겼을 때 ----
constexpr uint32_t STALE_MS = 2UL * 60 * 1000;         // 이만큼 소식이 없으면 온도 감지로 넘어갑니다
constexpr uint32_t BLIND_MS = 60UL * 60 * 1000;        // 센서도 없을 때 계속 도는 한도
constexpr float TEMP_RISE_C = 6;    // 평소보다 이만큼 오르면 출력 시작으로 봅니다
constexpr float TEMP_FALL_C = 4;    // 최고점에서 이만큼 내려가면 출력 종료로 봅니다
constexpr uint32_t TEMP_FALL_MS = 3UL * 60 * 1000;     // 내려간 상태가 이만큼 이어져야 합니다
constexpr uint32_t BASE_TAU_MS = 3UL * 60 * 60 * 1000; // 평소 온도가 방 온도를 따라가는 속도

// ---- 공기 상태 ----
constexpr uint32_t PMS_WARMUP_MS = 30UL * 1000;        // 깨어난 뒤 이만큼은 값을 버립니다
constexpr uint32_t PMS_AWAKE_MS = 45UL * 1000;         // 대기 중에는 이만큼만 깨우고
constexpr uint32_t PMS_EVERY_MS = 5UL * 60 * 1000;     // 이 간격으로 잽니다 (레이저 수명 절약)
