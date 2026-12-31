// Project 9, phase 5: mode C plus XSHUT hold, WiFi fast reconnect,
// LED control, and MQTT over TLS on port 8883.
// SENSOR_MODE still selects the wait method. Phase 5 measurements use mode C.
// SENSOR_MODE in common.h selects the wait method:
//   A  delay() baseline
//   B  light sleep, timer or GPIO 9
//   C  deep sleep, timer or GPIO 3 jumpered to GPIO 9
//
// Mode B notes:
//   ISR: the CPU is stopped in light sleep, so the FALLING interrupt cannot
//   run during the wait. GPIO 9 wakes the chip, and the wakeup cause is logged.
//   Wi-Fi: the radio is already disconnected after a publish. Light sleep
//   keeps RAM, so the spot state survives without RTC memory.
//   Monitor: USB serial can pause across light sleep. The meter still sees
//   the Serial0 markers on GPIO 21.
//
// Mode C notes:
//   Deep sleep restarts the program. Spot state is kept in RTC_DATA_ATTR.
//   Wi-Fi starts only on a report wakeup: first decision, state change, or 30 s.
//   ESP32-C3 deep sleep can wake only on GPIO 0..5, so BOOT on GPIO 9 needs
//   a jumper from GPIO 3 to GPIO 9, with GPIO 3 set INPUT_PULLUP.
//   This Arduino core exposes esp_deep_sleep_enable_gpio_wakeup(). An ESP-IDF 6
//   tree may name or place that call differently; check the installed header.
//   XSHUT is on GPIO 4. Deep sleep drives it low and holds that level.
//   Active current is the #measure stage. Idle and deep-sleep current are the
//   #wait stage, averaged over a long run so the wake spikes do not dominate.

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <Wire.h>
#include <VL53L0X.h>
#include <PubSubClient.h>
#include <time.h>
#include "driver/gpio.h"
#include "esp_sleep.h"
#include "common.h"
#include "course_ca.h"

static VL53L0X tof;
static WiFiClientSecure net;
static PubSubClient mqtt(net);

static char deviceId[16];
static char topicSpot[48];

static volatile bool bootPressed = false;

static bool occupied = false;
static bool haveState = false;
static uint16_t lastMm = 0;
static bool lastTimedOut = false;

static uint32_t lastPublishMs = 0;
static bool publishedOnce = false;
static bool publishedOccupied = false;
static bool tofOk = false;

// Deep sleep restarts the program, so the spot state has to live in RTC memory.
RTC_DATA_ATTR static bool rtcOccupied = false;
RTC_DATA_ATTR static bool rtcHaveState = false;
RTC_DATA_ATTR static bool rtcPublishedOnce = false;
RTC_DATA_ATTR static bool rtcPublishedOccupied = false;
RTC_DATA_ATTR static uint32_t rtcWakesSincePublish = 0;
RTC_DATA_ATTR static uint32_t rtcWakeCount = 0;
RTC_DATA_ATTR static bool rtcWifiHint = false;
RTC_DATA_ATTR static int32_t rtcWifiChannel = 0;
RTC_DATA_ATTR static uint8_t rtcWifiBssid[6] = {0};

static void IRAM_ATTR onBootFalling() {
  bootPressed = true;
}

static void logLine(const char *line) {
  Serial.println(line);
  Serial0.println(line);
  Serial.flush();
  Serial0.flush();
}

static void logf(const char *fmt, ...) {
  char buf[192];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  logLine(buf);
}

static void setBlueLed(bool on) {
#if LED_ENABLE
  digitalWrite(PIN_LED_BLUE, on ? LOW : HIGH);
#else
  (void)on;
  digitalWrite(PIN_LED_BLUE, HIGH);
#endif
}

static void tofPowerOn() {
  pinMode(PIN_TOF_XSHUT, OUTPUT);
  digitalWrite(PIN_TOF_XSHUT, HIGH);
  gpio_hold_dis((gpio_num_t)PIN_TOF_XSHUT);
  gpio_deep_sleep_hold_dis();
  delay(10);
}

static void tofPowerOffHold() {
  pinMode(PIN_TOF_XSHUT, OUTPUT);
  digitalWrite(PIN_TOF_XSHUT, LOW);
  gpio_hold_en((gpio_num_t)PIN_TOF_XSHUT);
  gpio_deep_sleep_hold_en();
}

static void rememberWifi() {
  rtcWifiChannel = WiFi.channel();
  const uint8_t *bssid = WiFi.BSSID();
  if (bssid == nullptr) return;
  memcpy(rtcWifiBssid, bssid, 6);
  rtcWifiHint = true;
}

static void makeDeviceId() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(deviceId, sizeof(deviceId), "c3-%02x%02x%02x", mac[3], mac[4], mac[5]);
  snprintf(topicSpot, sizeof(topicSpot), "project9/%s/spot", deviceId);
}

static bool waitForWifi(uint32_t timeoutMs) {
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - start >= timeoutMs) return false;
    delay(50);
  }
  return true;
}

static bool connectWifiOnce() {
  if (WiFi.status() == WL_CONNECTED) return true;

  WiFi.mode(WIFI_STA);
  if (rtcWifiHint) {
    logf("wifi: fast reconnect channel=%ld", (long)rtcWifiChannel);
    WiFi.begin(WIFI_SSID, WIFI_PASS, rtcWifiChannel, rtcWifiBssid);
    WiFi.setTxPower(WIFI_POWER_8_5dBm);
    if (waitForWifi(WIFI_ATTEMPT_MS)) {
      rememberWifi();
      return true;
    }
    logLine("wifi: fast reconnect failed, trying a full scan");
    WiFi.disconnect(true);
    delay(100);
    WiFi.mode(WIFI_STA);
  }

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  if (waitForWifi(WIFI_ATTEMPT_MS)) {
    rememberWifi();
    return true;
  }

  logLine("wifi: first attempt failed, retrying once");
  WiFi.disconnect(true);
  delay(100);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  if (waitForWifi(WIFI_ATTEMPT_MS)) {
    rememberWifi();
    return true;
  }

  logLine("wifi: retry failed");
  return false;
}

static bool syncClockOnce() {
  time_t now = time(nullptr);
  if (now >= MIN_VALID_EPOCH) return true;

  configTime(0, 0, NTP_HOST, NTP_HOST_FALLBACK);
  uint32_t start = millis();
  while (time(nullptr) < MIN_VALID_EPOCH) {
    if (millis() - start >= NTP_WAIT_MS) {
      logLine("ntp: clock not set");
      return false;
    }
    delay(50);
  }
  return true;
}

static bool mqttConnectOnce() {
  if (mqtt.connected()) return true;

  net.setCACert(COURSE_CA);
  mqtt.setServer(MQTT_HOST, MQTT_PORT_TLS);
  mqtt.setSocketTimeout(MQTT_ATTEMPT_MS / 1000);
  if (mqtt.connect(deviceId, deviceId, MQTT_PASS)) return true;

  logf("mqtt: TLS connect to %s:%d failed, state=%d, retrying once on %s",
       MQTT_HOST, MQTT_PORT_TLS, mqtt.state(), MQTT_HOST_FALLBACK);
  mqtt.setServer(MQTT_HOST_FALLBACK, MQTT_PORT_TLS);
  if (mqtt.connect(deviceId, deviceId, MQTT_PASS)) return true;

  logf("mqtt: retry failed, state=%d", mqtt.state());
  return false;
}

static void isoUtc(char *out, size_t outLen) {
  time_t now = time(nullptr);
  if (now < MIN_VALID_EPOCH) {
    snprintf(out, outLen, "unsynced");
    return;
  }
  struct tm tmUtc;
  gmtime_r(&now, &tmUtc);
  strftime(out, outLen, "%Y-%m-%dT%H:%M:%SZ", &tmUtc);
}

static void sensorInit() {
  tofPowerOn();
  Wire.begin(PIN_TOF_SDA, PIN_TOF_SCL);
  tof.setTimeout(200);
  tofOk = tof.init();
  if (tofOk) logLine("tof: init ok");
  else logLine("tof: init failed, check SDA=GPIO6 SCL=GPIO7 and 3V3/GND");
}

static void measureOnce() {
  logLine(MARK_MEASURE);

  if (!tofOk) {
    logLine("tof: sensor not initialised");
    lastTimedOut = true;
    lastMm = 0;
    return;
  }

  uint16_t mm = tof.readRangeSingleMillimeters();
  bool timedOut = tof.timeoutOccurred();
  lastMm = mm;
  lastTimedOut = timedOut;

  bool next = occupied;
  if (!haveState) next = false;

  if (timedOut || mm >= TOF_NO_TARGET_MM) {
    next = false;
  } else if (mm < OCCUPIED_BELOW_MM) {
    next = true;
  } else if (mm > FREE_ABOVE_MM) {
    next = false;
  }

  bool changed = !haveState || next != occupied;
  occupied = next;
  haveState = true;
  setBlueLed(occupied);

  logf("tof: mm=%u timeout=%d state=%s changed=%d",
       (unsigned)mm, timedOut ? 1 : 0, occupied ? "occupied" : "free", changed ? 1 : 0);
}

static bool publishSpot() {
  logLine(MARK_WIFI);
  if (!connectWifiOnce()) return false;
  logf("wifi: connected ip=%s rssi=%d", WiFi.localIP().toString().c_str(), WiFi.RSSI());

  if (!syncClockOnce()) {
    logLine("tls: clock not set, certificate check may fail");
  }

  logLine(MARK_MQTT);
  if (!mqttConnectOnce()) {
    WiFi.disconnect(true);
    return false;
  }

  char ts[24];
  isoUtc(ts, sizeof(ts));

  char payload[192];
  snprintf(payload, sizeof(payload),
           "{\"id\":\"%s\",\"spot\":\"%s\",\"mm\":%u,\"timeout\":%s,\"ts\":\"%s\"}",
           deviceId,
           occupied ? "occupied" : "free",
           (unsigned)lastMm,
           lastTimedOut ? "true" : "false",
           ts);

  bool ok = mqtt.publish(topicSpot, payload, true);
  mqtt.loop();
  logf("mqtt: TLS publish %s retained=%d payload=%s", topicSpot, ok ? 1 : 0, payload);

  mqtt.disconnect();
  WiFi.disconnect(true);
  return ok;
}

static void maybePublish() {
  bool due = !publishedOnce || (millis() - lastPublishMs >= PUBLISH_PERIOD_MS);
  bool stateChanged = haveState && (!publishedOnce || publishedOccupied != occupied);

  if (haveState && (stateChanged || due)) {
    if (publishSpot()) {
      publishedOnce = true;
      publishedOccupied = occupied;
      lastPublishMs = millis();
    }
  }
}

static void waitDelay(uint32_t waitMs) {
  logLine(MARK_WAIT);
  bootPressed = false;
  uint32_t start = millis();
  while (millis() - start < waitMs) {
    if (bootPressed) {
      bootPressed = false;
      logLine("boot: wait interrupted");
      return;
    }
    delay(20);
  }
}

static void waitLightSleep(uint32_t waitMs) {
  logLine(MARK_WAIT);
  Serial.flush();
  Serial0.flush();

  // Light sleep keeps RAM. GPIO 9 can wake the chip directly.
  gpio_wakeup_enable((gpio_num_t)PIN_BOOT, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_sleep_enable_timer_wakeup((uint64_t)waitMs * 1000ULL);

  esp_light_sleep_start();

  // USB CDC often needs a moment after light sleep before Serial is usable.
  delay(50);
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  if (cause == ESP_SLEEP_WAKEUP_GPIO) logLine("boot: light sleep woke on GPIO 9");
  else logLine("timer: light sleep woke");
}

static void enterDeepSleep(uint32_t waitMs) {
  logLine(MARK_WAIT);
  Serial.flush();
  Serial0.flush();
  tofPowerOffHold();

  // ESP32-C3 deep sleep can wake only on GPIO 0..5. GPIO 9 cannot do it.
  // The jumper from GPIO 3 to GPIO 9 lets the BOOT button pull GPIO 3 low.
  pinMode(PIN_DEEP_WAKE, INPUT_PULLUP);
  esp_sleep_enable_timer_wakeup((uint64_t)waitMs * 1000ULL);
  esp_err_t wakeErr = esp_deep_sleep_enable_gpio_wakeup(1ULL << PIN_DEEP_WAKE, ESP_GPIO_WAKEUP_GPIO_LOW);
  if (wakeErr != ESP_OK) logf("deep: GPIO %d wakeup rejected, err=%d", PIN_DEEP_WAKE, (int)wakeErr);
  esp_deep_sleep_start();
}

static void commonPins() {
  pinMode(PIN_LED_BLUE, OUTPUT);
  setBlueLed(false);
  pinMode(PIN_BOOT, INPUT_PULLUP);
}

void setupA() {
  attachInterrupt(digitalPinToInterrupt(PIN_BOOT), onBootFalling, FALLING);
  WiFi.mode(WIFI_STA);
  makeDeviceId();
  logf("sensor: mode A delay, id=%s", deviceId);
  sensorInit();
}

void loopA() {
  measureOnce();
  maybePublish();
  waitDelay(SAMPLE_PERIOD_MS);
}

void setupB() {
  WiFi.mode(WIFI_STA);
  makeDeviceId();
  logf("sensor: mode B light sleep, id=%s", deviceId);
  sensorInit();
}

void loopB() {
  measureOnce();
  maybePublish();
  waitLightSleep(SAMPLE_PERIOD_MS);
}

void setupC() {
  rtcWakeCount++;
  occupied = rtcOccupied;
  haveState = rtcHaveState;
  publishedOnce = rtcPublishedOnce;
  publishedOccupied = rtcPublishedOccupied;

  WiFi.mode(WIFI_STA);
  makeDeviceId();
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  logf("sensor: phase 5 mode C, wake=%lu cause=%d id=%s tls=%d led=%d",
       (unsigned long)rtcWakeCount, (int)cause, deviceId, MQTT_PORT_TLS, LED_ENABLE);
  sensorInit();
}

void loopC() {
  measureOnce();
  rtcOccupied = occupied;
  rtcHaveState = haveState;

  rtcWakesSincePublish++;
  bool due = !publishedOnce || (rtcWakesSincePublish * (SAMPLE_PERIOD_MS / 1000) >= (PUBLISH_PERIOD_MS / 1000));
  bool stateChanged = haveState && (!publishedOnce || publishedOccupied != occupied);

  // Deep sleep drops the WiFi connection, so WiFi is started only when a report is due.
  if (haveState && (stateChanged || due)) {
    if (publishSpot()) {
      publishedOnce = true;
      publishedOccupied = occupied;
      rtcPublishedOnce = true;
      rtcPublishedOccupied = occupied;
      rtcWakesSincePublish = 0;
    }
  }

  enterDeepSleep(SAMPLE_PERIOD_MS);
}

void setup() {
  Serial.begin(SERIAL_BAUD);
  Serial0.begin(SERIAL_BAUD, SERIAL_8N1, 20, PIN_SENSOR_TX);
  delay(200);
  commonPins();

#if SENSOR_MODE == 'A'
  setupA();
#elif SENSOR_MODE == 'B'
  setupB();
#elif SENSOR_MODE == 'C'
  setupC();
#else
#error "SENSOR_MODE must be A, B, or C"
#endif
}

void loop() {
#if SENSOR_MODE == 'A'
  loopA();
#elif SENSOR_MODE == 'B'
  loopB();
#elif SENSOR_MODE == 'C'
  loopC();
#endif
}
