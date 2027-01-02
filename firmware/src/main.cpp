// X2D 연동 공기청정기. ESP32-C3
// 프린터 상태는 읽기만 하고, 프린터에 동작 명령은 보내지 않습니다.
#include <Arduino.h>
#include <ArduinoOTA.h>
#include <U8g2lib.h>
#include <VOCGasIndexAlgorithm.h>
#include <Wire.h>
#include <OneWire.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WiFiManager.h>
#include <esp_task_wdt.h>
#include "air.h"
#include "config.h"
#include "logic.h"
#include "report.h"

static const char* HOSTNAME = "x2d-purifier";
static Preferences prefs;
static String printerIp, printerSerial, accessCode;

static SemaphoreHandle_t lock;
static Report shared;              // lock으로 보호
static bool heard = false;         // lock으로 보호
static uint32_t heardAt = 0;       // lock으로 보호

static Purifier purifier;
static WebServer web(80);
static OneWire wire(PIN_PROBE);
static float probeC = NAN;

// DS18B20 하나만 쓰므로 주소 검색 없이 바로 읽습니다. 측정에는 0.75초가 걸립니다.
static void startProbe() {
  wire.reset();
  wire.skip();
  wire.write(0x44);
}
static float readProbe() {
  uint8_t d[9];
  if (!wire.reset()) return -127;
  wire.skip();
  wire.write(0xBE);
  for (auto& b : d) b = wire.read();
  if (OneWire::crc8(d, 8) != d[8]) return -127;
  return (int16_t)(d[1] << 8 | d[0]) / 16.0f;
}
static uint8_t fanPct = 0;
static uint32_t rpm = 0, filterSec = 0;
static bool stalled = false;
static uint32_t vbusMv = 0;        // USB로 들어온 전압
static bool powered() { return vbusMv >= VBUS_OK_MV; }
static void readVbus() { vbusMv = analogReadMilliVolts(PIN_VBUS) * 122 / 22; }
static volatile uint32_t pulses = 0;
static void IRAM_ATTR onTach() { pulses++; }

// 트랜지스터가 뒤집으므로 핀이 LOW면 팬은 최고 속도입니다. 보드가 멈춰도 팬은 도는 쪽입니다.
static void setFan(uint8_t pct) { ledcWrite(PIN_FAN_PWM, 1023 - (1023 * pct) / 100); }

// ---------- 공기 상태 센서와 화면 ----------
static U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0);
static VOCGasIndexAlgorithm vocIndex;
static PmsParser pms;
static int pm25 = -1, pm10 = -1, voc = -1;  // -1: 센서가 없거나 준비 중
static uint32_t pmsAt = 0;

static void airBegin() {
  Wire.begin(PIN_SDA, PIN_SCL, 400000);
  Serial1.begin(9600, SERIAL_8N1, PIN_PMS_RX, -1);
  pinMode(PIN_PMS_SET, OUTPUT);
  digitalWrite(PIN_PMS_SET, HIGH);
  oled.begin();
}

// 미세먼지: 정화 중에는 계속, 대기 중에는 5분마다 잠깐 잽니다.
static void readDust(uint32_t now, bool running) {
  static bool awake = true;
  static uint32_t changed = 0;
  if (running && !awake) { awake = true; changed = now; }
  else if (!running && awake && now - changed > PMS_AWAKE_MS) { awake = false; changed = now; }
  else if (!awake && now - changed > PMS_EVERY_MS) { awake = true; changed = now; }
  digitalWrite(PIN_PMS_SET, awake ? HIGH : LOW);
  while (Serial1.available()) {
    if (pms.feed(Serial1.read()) && awake && now - changed > PMS_WARMUP_MS) { pm25 = pms.pm25; pm10 = pms.pm10; pmsAt = now; }
  }
  if (now - pmsAt > 2 * PMS_EVERY_MS) pm25 = pm10 = -1;
}

// VOC: 1초마다 부릅니다. 이번에 지난번 측정값을 읽고 새 측정을 시킵니다.
static void readVoc() {
  uint8_t d[3];
  static bool asked = false;
  if (asked && Wire.requestFrom(0x59, 3) == 3) {
    for (auto& b : d) b = Wire.read();
    if (crc8(d, 2) == d[2]) {
      const int v = vocIndex.process(d[0] << 8 | d[1]);
      voc = v > 0 ? v : -1;  // 처음 45초쯤은 0입니다
    }
  }
  static const uint8_t measure[] = {0x26, 0x0F, 0x80, 0x00, 0xA2, 0x66, 0x66, 0x93};  // 습도 50%, 25도 기준
  Wire.beginTransmission(0x59);
  Wire.write(measure, sizeof measure);
  asked = Wire.endTransmission() == 0;
  if (!asked) voc = -1;
}

static void drawBars(int x, int y, int grade) {  // 칸이 많이 찰수록 나쁨
  for (int i = 0; i < 4; i++) {
    if (i <= grade) oled.drawBox(x + i * 9, y, 7, 6);
    else oled.drawFrame(x + i * 9, y, 7, 6);
  }
}

static void drawScreen(uint32_t now) {
  char s[24];
  oled.clearBuffer();
  oled.setFont(u8g2_font_helvR08_tr);
  oled.drawStr(0, 9, "PM2.5");
  oled.drawStr(74, 9, "VOC");
  oled.setFont(u8g2_font_helvB18_tr);
  if (pm25 >= 0) snprintf(s, sizeof s, "%d", pm25); else strcpy(s, "--");
  oled.drawStr(0, 33, s);
  if (voc >= 0) snprintf(s, sizeof s, "%d", voc); else strcpy(s, "--");
  oled.drawStr(74, 33, s);
  if (pm25 >= 0) drawBars(0, 38, gradePm25(pm25));
  if (voc >= 0) drawBars(74, 38, gradeVoc(voc));
  oled.setFont(u8g2_font_helvR08_tr);
  const uint32_t left = (purifier.purgeLeft(now) + 999) / 1000;
  if (purifier.mode() == Mode::Overheat) strcpy(s, "TOO HOT - UNPLUG");
  else if (!powered()) strcpy(s, "NEED 9V USB-C PD");
  else if (stalled) strcpy(s, "CHECK FAN");
  else if (purifier.mode() == Mode::Run) snprintf(s, sizeof s, "PRINTING  %u%%", fanPct);
  else if (purifier.mode() == Mode::Purge) snprintf(s, sizeof s, "CLEARING  %lu:%02lu", (unsigned long)(left / 60), (unsigned long)(left % 60));
  else if (purifier.mode() == Mode::Manual) strcpy(s, "MANUAL");
  else strcpy(s, purifier.linked() ? "READY" : "READY  (NO PRINTER)");
  oled.drawStr(0, 62, s);
  oled.setContrast(purifier.mode() == Mode::Off ? 1 : 160);  // 대기 중에는 어둡게
  oled.sendBuffer();
}

// ---------- 프린터 연결 (별도 태스크: 연결이 늦어도 버튼과 팬은 바로 반응) ----------
static WiFiClientSecure tls;
static PubSubClient mqtt(tls);

static void onReport(char*, uint8_t* data, unsigned int len) {
  xSemaphoreTake(lock, portMAX_DELAY);
  Report r = shared;
  xSemaphoreGive(lock);
  const char* json = (const char*)data;
  if (!readReport(json, len, r)) return;
  xSemaphoreTake(lock, portMAX_DELAY);
  shared = r;
  if (r.job != Job::Unknown) { heard = true; heardAt = millis(); }
  xSemaphoreGive(lock);
}

static void printerTask(void*) {
  // 프린터는 자체 인증서를 씁니다. 집 안 네트워크에서만 쓰는 것을 전제로 검증을 생략합니다.
  tls.setInsecure();
  tls.setHandshakeTimeout(10);
  mqtt.setServer(printerIp.c_str(), 8883);
  mqtt.setCallback(onReport);
  mqtt.setBufferSize(40960);  // 전체 상태가 12~25 KB입니다
  mqtt.setKeepAlive(30);
  const String id = String(HOSTNAME) + "-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  const String report = "device/" + printerSerial + "/report";
  const String request = "device/" + printerSerial + "/request";
  uint32_t wait = 2000;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      // 정전 뒤에 공유기가 늦게 켜져도 다시 붙습니다.
      static uint32_t tried = 0;
      if (millis() - tried > 30000) { tried = millis(); WiFi.mode(WIFI_STA); WiFi.begin(); }
      delay(1000);
      continue;
    }
    if (printerIp.isEmpty()) { delay(1000); continue; }
    if (!mqtt.connected()) {
      if (mqtt.connect(id.c_str(), "bblp", accessCode.c_str())) {
        wait = 2000;
        mqtt.subscribe(report.c_str());
        // 전체 상태를 한 번만 요청합니다. 그 뒤로는 프린터가 알아서 보냅니다.
        mqtt.publish(request.c_str(), "{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}");
        Serial.println("printer: connected");
      } else {
        Serial.printf("printer: failed, state %d\n", mqtt.state());
        delay(wait);
        wait = min<uint32_t>(wait * 2, 60000);
        continue;
      }
    }
    mqtt.loop();
    delay(10);
  }
}

// ---------- 설정 화면 ----------
static void setupWifi(bool force) {
  prefs.begin("purifier", false);
  printerIp = prefs.getString("ip", "");
  printerSerial = prefs.getString("serial", "");
  accessCode = prefs.getString("code", "");
  filterSec = prefs.getUInt("filter", 0);

  WiFiManager wm;
  WiFiManagerParameter ip("ip", "X2D IP 주소", printerIp.c_str(), 40);
  WiFiManagerParameter serial("serial", "X2D 시리얼 번호", printerSerial.c_str(), 32);
  WiFiManagerParameter code("code", "X2D 액세스 코드 (비우면 저장된 값 유지)", "", 16);  // 누구나 접속하는 설정 화면이라 저장된 값을 보이지 않습니다
  wm.addParameter(&ip);
  wm.addParameter(&serial);
  wm.addParameter(&code);
  wm.setHostname(HOSTNAME);
  wm.setBreakAfterConfig(true);
  wm.setSaveConfigCallback([&]() {
    String s = serial.getValue();
    s.trim();
    s.toUpperCase();  // 토픽은 대소문자를 구분합니다
    prefs.putString("ip", ip.getValue());
    prefs.putString("serial", s);
    if (*code.getValue()) prefs.putString("code", code.getValue());
  });
  // 집 Wi-Fi가 잠시 꺼져 있어도 3분 뒤에는 온도 감지만으로 동작을 시작합니다.
  wm.setConfigPortalTimeout(force ? 600 : 180);
  const bool need = force || printerIp.isEmpty() || printerSerial.isEmpty() || accessCode.isEmpty();
  if (need) wm.startConfigPortal("X2D-Purifier");
  else wm.autoConnect("X2D-Purifier");
  printerIp = prefs.getString("ip", "");
  printerSerial = prefs.getString("serial", "");
  accessCode = prefs.getString("code", "");
  WiFi.setAutoReconnect(true);
}

// ---------- 상태 페이지: http://x2d-purifier.local ----------
static void showStatus() {
  static const char* names[] = {"대기", "출력 중 정화", "출력 후 정화", "수동", "과열로 멈춤. 프린터를 확인하고 전원을 뺐다 꽂으세요"};
  xSemaphoreTake(lock, portMAX_DELAY);
  const Report r = shared;
  xSemaphoreGive(lock);
  String h = F("<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'><meta http-equiv=refresh content=5>"
               "<title>X2D 공기청정기</title><style>body{font:18px system-ui;margin:2em;max-width:26em}dt{color:#777}dd{margin:0 0 1em;font-size:1.3em}</style><dl>");
  auto row = [&](const char* k, const String& v) { h += "<dt>"; h += k; h += "<dd>"; h += v; };
  row("상태", names[(int)purifier.mode()]);
  const uint32_t left = purifier.purgeLeft(millis());
  if (left) row("남은 시간", String(left / 1000) + "초");
  row("팬", String(fanPct) + "% · " + String(rpm) + " rpm" + (stalled ? " · 팬이 돌지 않습니다" : ""));
  row("USB 전원", String(vbusMv / 1000.0f, 1) + " V" + (powered() ? "" : " · 팬을 돌리려면 9V를 주는 USB PD 충전기(20W 이상)가 필요합니다"));
  row("프린터", purifier.linked() ? "연결됨" : isnan(probeC) ? "연결 안 됨 (온도 센서 없음)" : "연결 안 됨, 온도로 감지 중");
  if (purifier.linked() && r.chamber >= 0) row("챔버 (프린터 값)", String(r.chamber) + " °C");
  if (!isnan(probeC)) row("배기구 센서", String(probeC, 1) + " °C");
  static const char* grade[] = {"좋음", "보통", "나쁨", "매우 나쁨"};
  row("실내 초미세먼지 PM2.5", pm25 < 0 ? String("측정 준비 중") : String(pm25) + " µg/m³ · " + grade[gradePm25(pm25)]);
  row("실내 미세먼지 PM10", pm10 < 0 ? String("측정 준비 중") : String(pm10) + " µg/m³ · " + grade[gradePm10(pm10)]);
  row("정화된 공기 VOC 지수 (평소 = 100)", voc < 0 ? String("측정 준비 중") : String(voc) + " · " + grade[gradeVoc(voc)]);
  row("필터 사용 시간", String(filterSec / 3600) + "시간");
  web.send(200, "text/html", h + "</dl>");
}

void setup() {
  ledcAttach(PIN_FAN_PWM, 25000, 10);
  setFan(0);
  Serial.begin(115200);
  analogSetPinAttenuation(PIN_VBUS, ADC_11db);
  readVbus();
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  ledcAttach(PIN_LED, 1000, 8);
  pinMode(PIN_FAN_TACH, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_FAN_TACH), onTach, FALLING);
  airBegin();
  startProbe();

  lock = xSemaphoreCreateMutex();
  ledcWrite(PIN_LED, 40);
  // 버튼을 누른 채 전원을 켜면 설정 화면이 열립니다.
  oled.setFont(u8g2_font_helvR08_tr);
  oled.drawStr(0, 24, "Starting. Setup Wi-Fi:");
  oled.drawStr(0, 44, "X2D-Purifier");
  oled.sendBuffer();
  setupWifi(digitalRead(PIN_BUTTON) == LOW);

  ArduinoOTA.setHostname(HOSTNAME);
  // 액세스 코드가 없으면 무선 업데이트를 열지 않습니다.
  if (!accessCode.isEmpty()) {
    ArduinoOTA.setPassword(accessCode.c_str());
    ArduinoOTA.onProgress([](unsigned, unsigned) { esp_task_wdt_reset(); });
    ArduinoOTA.begin();
  }
  web.on("/", showStatus);
  web.begin();
  xTaskCreate(printerTask, "printer", 12288, nullptr, 1, nullptr);

  // 여기부터 loop가 30초 넘게 멈추면 보드를 다시 켭니다. 켜진 뒤에는 프린터 상태를 새로 받습니다.
  const esp_task_wdt_config_t wdt = {.timeout_ms = WATCHDOG_MS, .idle_core_mask = 0, .trigger_panic = true};
  if (esp_task_wdt_reconfigure(&wdt) != ESP_OK) esp_task_wdt_init(&wdt);
  esp_task_wdt_add(nullptr);
}

static bool resetFilter = false;
static bool buttonPressed(uint32_t now) {
  static bool down = false;
  static uint32_t changed = 0;
  const bool d = digitalRead(PIN_BUTTON) == LOW;
  if (d == down || now - changed < 40) return false;
  const uint32_t held = now - changed;
  down = d;
  changed = now;
  if (!d && held >= RESET_HOLD_MS) { resetFilter = true; return false; }  // 길게: 필터 시간 초기화
  return !d;  // 짧게: 뗄 때 한 번
}

static void showLed(uint32_t now) {
  uint8_t v;
  if (stalled || !powered() || purifier.mode() == Mode::Overheat) v = (now / 150) % 2 ? 255 : 0;  // 빠르게 깜빡임: 팬 고장, 과열, 충전기 전압 부족
  else if (purifier.mode() == Mode::Purge) v = 30 + 225 * (0.5f + 0.5f * sinf(now / 500.0f));  // 숨쉬기: 마지막 5분
  else if (purifier.mode() != Mode::Off) v = 255;                               // 켜짐: 정화 중
  else if (purifier.linked()) v = 12;                                           // 은은하게: 대기
  else v = now % 3000 < 80 ? 120 : 0;                                           // 가끔 깜빡임: 프린터 연결 안 됨
  ledcWrite(PIN_LED, v);
}

void loop() {
  const uint32_t now = millis();
  esp_task_wdt_reset();
  ArduinoOTA.handle();
  web.handleClient();

  static uint32_t second = 0;
  if (now - second >= 1000) {
    const uint32_t dt = now - second;
    second = now;
    const float t = readProbe();
    // -127: 없음. 85는 센서가 막 켜졌을 때의 값이라, 직전에도 뜨거웠을 때만 믿습니다.
    probeC = (t <= -100 || (t == 85.0f && !(probeC > 70))) ? NAN : t;
    startProbe();

    noInterrupts();
    const uint32_t n = pulses;
    pulses = 0;
    interrupts();
    rpm = n * 30000UL / dt;  // 한 바퀴에 두 번
    static uint8_t still = 0;
    still = (fanPct >= 20 && rpm < 100) ? min(still + 1, 20) : 0;
    stalled = still >= 10;

    readVbus();
    readVoc();
    drawScreen(now);

    static uint32_t unsaved = 0;
    if (fanPct) { filterSec++; unsaved++; }
    if (resetFilter) { resetFilter = false; filterSec = 0; prefs.putUInt("filter", 0); unsaved = 0; }
    if (unsaved >= 1800 || (!fanPct && unsaved)) { prefs.putUInt("filter", filterSec); unsaved = 0; }
  }

  Inputs in;
  xSemaphoreTake(lock, portMAX_DELAY);
  in.job = shared.job;
  in.bedTarget = shared.bedTarget;
  in.heard = heard;
  in.heardAt = heardAt;
  xSemaphoreGive(lock);
  in.probe = probeC;
  in.press = buttonPressed(now);
  // 프린터 소식은 다른 태스크가 적으므로, now 뒤에 도착한 시각이 섞이지 않게 시계를 다시 읽습니다.
  fanPct = purifier.update(millis(), in);
  if (!powered()) fanPct = 0;  // 팬 전원 회로가 꺼져 있습니다. 필터 시간도 세지 않습니다
  setFan(fanPct);
  readDust(now, fanPct > 0);
  showLed(now);
  delay(5);
}
