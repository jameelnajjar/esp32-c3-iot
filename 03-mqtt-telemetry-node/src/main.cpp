#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <dhtnew.h>
#include <time.h>
#include <sys/time.h>

// ===========================================================================
// Configuration
// ===========================================================================

#define WIFI_SSID             "YOUR_WIFI_SSID"
#define WIFI_PASSWORD         "YOUR_WIFI_PASSWORD"
#define MQTT_BROKER           "server"
#define MQTT_PORT             1883
#define NTP_SERVER_PRIMARY    "server"      // second server is the gateway IP, filled at runtime

#define DHT_GPIO              4

// Reported in the retained status. The Task Master only sends tasks that
// belong to this stage or below. Everything up to stage 5 is implemented.
#define STAGE                 5

#define TELEMETRY_PERIOD_MS   10000
#define SENSOR_RETRY_MS       2000          // retry sooner after a failed DHT read
#define FIRST_SAMPLE_MS       2000          // DHT11 needs ~1s after power up

#define WIFI_ATTEMPT_MS       8000          // give one WiFi.begin this long before backing off
#define MQTT_BUFFER_BYTES     2560          // history answers do not fit in 256
#define TX_JSON_BYTES         2048
#define RING_SIZE             100
#define HISTORY_MAX           20
#define FLUSH_PER_PASS        10            // replay at most this many readings per loop pass

#define TASK_QUEUE_LEN        6
#define TASK_MAX_BYTES        1024
#define PENDING_AT_LEN        4
#define TID_MAX_BYTES         48

#define MIN_VALID_EPOCH_S     1700000000L   // anything earlier means "clock not synced"

// ===========================================================================
// Identity and topics
// ===========================================================================

static char deviceId[16];
static char deviceMac[18];
static char topicStatus[40];
static char topicTelemetry[40];
static char topicTask[40];
static char topicAnswer[40];
static char topicPenalty[40];
static char gatewayStr[16];                 // must stay valid: lwIP keeps the pointer

static WiFiClient   netLink;
static PubSubClient broker(netLink);
static DHTNEW       sensor(DHT_GPIO);

static char txBuf[TX_JSON_BYTES];           // one buffer for every outgoing JSON

// ===========================================================================
// Stage 3: clock (SNTP against the router, no internet)
// ===========================================================================

// Epoch milliseconds in UTC, or 0 while the clock has never been synced.
// gettimeofday() gives microseconds, which is what keeps us inside 250 ms.
static int64_t now_ms()
{
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  if (tv.tv_sec < MIN_VALID_EPOCH_S) return 0;
  return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static void start_sntp()
{
  snprintf(gatewayStr, sizeof(gatewayStr), "%s", WiFi.gatewayIP().toString().c_str());
  configTime(0, 0, NTP_SERVER_PRIMARY, gatewayStr);
  Serial.printf("[NTP] asking %s and %s\n", NTP_SERVER_PRIMARY, gatewayStr);
}

static void log_sync_once()
{
  static bool logged = false;
  if (!logged && now_ms() > 0) {
    logged = true;
    Serial.printf("[NTP] synced, epoch ms = %lld\n", (long long)now_ms());
  }
}

// ===========================================================================
// Identity
// ===========================================================================

static void build_identity()
{
  WiFi.mode(WIFI_STA);
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(deviceId, sizeof(deviceId), "c3-%02x%02x%02x", mac[3], mac[4], mac[5]);
  snprintf(deviceMac, sizeof(deviceMac), "%s", WiFi.macAddress().c_str());
  snprintf(topicStatus,    sizeof(topicStatus),    "project4/%s/status",    deviceId);
  snprintf(topicTelemetry, sizeof(topicTelemetry), "project4/%s/telemetry", deviceId);
  snprintf(topicTask,      sizeof(topicTask),      "project4/%s/task",      deviceId);
  snprintf(topicAnswer,    sizeof(topicAnswer),    "project4/%s/answer",    deviceId);
  snprintf(topicPenalty,   sizeof(topicPenalty),   "project4/%s/penalty",   deviceId);
  Serial.printf("[ID] %s  mac %s\n", deviceId, deviceMac);
}

// ===========================================================================
// Stage 1 + 5: sensor and the ring buffer of readings
// ===========================================================================

struct Reading {
  uint32_t seq;
  uint32_t uptimeMs;
  int64_t  ts;          // epoch ms, 0 when measured before the first sync
  float    tempC;
  bool     sent;
};

static Reading  ring[RING_SIZE];
static int      ringStart = 0;              // index of the oldest reading
static int      ringCount = 0;
static uint32_t nextSeq = 0;                // seq of the next reading to be measured
static uint32_t lastPublishedSeq = 0;
static bool     havePublished = false;

static float    lastTemp = 0;               // newest valid DHT value (for reading/at tasks)
static int64_t  lastTempTs = 0;
static bool     haveLastTemp = false;

static uint32_t nextSampleAt = FIRST_SAMPLE_MS;

static Reading &ring_at(int i) { return ring[(ringStart + i) % RING_SIZE]; }

static void ring_push(const Reading &r)
{
  if (ringCount == RING_SIZE) {             // full: drop the oldest
    ringStart = (ringStart + 1) % RING_SIZE;
    ringCount--;
  }
  ring[(ringStart + ringCount) % RING_SIZE] = r;
  ringCount++;
}

// sensor.read() must return DHTLIB_OK before getTemperature() is trusted.
static bool read_temp(float &tempC)
{
  int rc = sensor.read();
  if (rc != DHTLIB_OK) {
    Serial.printf("[DHT] read failed (%d), not published\n", rc);
    return false;
  }
  tempC = sensor.getTemperature();
  lastTemp = tempC;
  lastTempTs = now_ms();
  haveLastTemp = true;
  return true;
}

// ===========================================================================
// Outgoing JSON helpers
// ===========================================================================

static bool publish_doc(const char *topic, JsonDocument &doc, bool retained = false)
{
  if (measureJson(doc) >= sizeof(txBuf)) {
    Serial.println("[TX] JSON too large for buffer");
    return false;
  }
  serializeJson(doc, txBuf, sizeof(txBuf));
  return broker.publish(topic, txBuf, retained);
}

static void publish_status()
{
  JsonDocument doc;
  doc["id"] = deviceId;
  doc["mac"] = deviceMac;
  doc["stage"] = STAGE;
  bool ok = publish_doc(topicStatus, doc, true);     // retained
  Serial.printf("[STATUS] %s %s\n", ok ? "sent" : "FAILED", txBuf);
}

static bool publish_reading(const Reading &r)
{
  JsonDocument doc;
  doc["id"] = deviceId;
  doc["seq"] = r.seq;
  doc["uptime_ms"] = r.uptimeMs;
  doc["temp_c"] = r.tempC;
  if (r.ts > 0) doc["ts"] = (long long)r.ts;         // omit ts if measured before sync
  bool ok = publish_doc(topicTelemetry, doc);
  if (ok) Serial.printf("[TELEMETRY] %s\n", txBuf);
  return ok;
}

// seq advances only when a reading is really measured, so a failed sensor
// read never leaves a hole. Publishing is separate (flush_service).
static void sample_service()
{
  uint32_t now = millis();
  if ((int32_t)(now - nextSampleAt) < 0) return;

  float t;
  if (!read_temp(t)) {
    nextSampleAt = now + SENSOR_RETRY_MS;
    return;
  }
  nextSampleAt = now + TELEMETRY_PERIOD_MS;

  Reading r;
  r.seq = nextSeq++;
  r.uptimeMs = now;
  r.ts = now_ms();
  r.tempC = t;
  r.sent = false;
  ring_push(r);
}

// Sends unsent readings oldest first, with their original seq and ts.
// After a ban this is what replays the backlog.
static void flush_service()
{
  int sentNow = 0;
  for (int i = 0; i < ringCount; i++) {
    Reading &r = ring_at(i);
    if (r.sent) continue;
    if (!publish_reading(r)) break;
    r.sent = true;
    lastPublishedSeq = r.seq;
    havePublished = true;
    if (++sentNow >= FLUSH_PER_PASS) break;
  }
}

// ===========================================================================
// Stage 2 + 3 + 4 + 5: tasks
// ===========================================================================

struct PendingAt {
  bool    used;
  char    tid[TID_MAX_BYTES];
  int64_t atMs;
};

static char       taskQueue[TASK_QUEUE_LEN][TASK_MAX_BYTES];
static int        qHead = 0, qCount = 0;
static PendingAt  pendingAt[PENDING_AT_LEN];

static void start_answer(JsonDocument &doc, const char *tid, bool ok, int64_t ts)
{
  if (tid) doc["tid"] = tid;
  doc["ok"] = ok;
  if (ts > 0) doc["ts"] = (long long)ts;
}

static void send_error(const char *tid, const char *msg)
{
  JsonDocument doc;
  start_answer(doc, tid, false, now_ms());
  doc["error"] = msg;
  publish_doc(topicAnswer, doc);
  Serial.printf("[ANSWER] %s\n", txBuf);
}

static void send_ok(const char *tid, JsonDocument &doc)
{
  publish_doc(topicAnswer, doc);
  Serial.printf("[ANSWER] %s\n", txBuf);
}

// Runs when the at_ms moment arrives. Reads the sensor then, and answers
// with that reading and the timestamp of the measurement.
static void answer_at(const char *tid)
{
  int64_t ts = now_ms();
  float t;
  if (read_temp(t)) {
    // fresh reading, ts taken just before it
  } else if (haveLastTemp) {
    t = lastTemp;                 // DHT11 refuses reads <1s apart: use its own timestamp
    ts = lastTempTs;
  } else {
    send_error(tid, "sensor read failed");
    return;
  }
  JsonDocument doc;
  start_answer(doc, tid, true, ts);
  doc["result"]["temp_c"] = t;
  send_ok(tid, doc);
}

static void pending_at_service()
{
  int64_t now = now_ms();
  if (now == 0) return;
  for (int i = 0; i < PENDING_AT_LEN; i++) {
    if (!pendingAt[i].used || now < pendingAt[i].atMs) continue;
    pendingAt[i].used = false;
    answer_at(pendingAt[i].tid);
  }
}

static void handle_history(const char *tid, JsonVariantConst args)
{
  if (!args["since_ms"].is<long long>() && !args["since_ms"].is<double>()) {
    send_error(tid, "args.since_ms must be a number");
    return;
  }
  long long since = args["since_ms"].as<long long>();

  int maxN = HISTORY_MAX;
  JsonVariantConst m = args["max"];
  if (!m.isNull()) {
    if (!m.is<long long>()) { send_error(tid, "args.max must be an integer"); return; }
    long long v = m.as<long long>();
    if (v < 1) { send_error(tid, "args.max must be >= 1"); return; }
    maxN = (v > HISTORY_MAX) ? HISTORY_MAX : (int)v;
  }

  // newest first, so a small max returns the most recent readings
  int picked[HISTORY_MAX];
  int n = 0;
  for (int i = ringCount - 1; i >= 0 && n < maxN; i--) {
    const Reading &r = ring_at(i);
    if (r.ts > 0 && r.ts >= since) picked[n++] = i;
  }

  JsonDocument doc;
  start_answer(doc, tid, true, now_ms());
  JsonArray arr = doc["result"]["readings"].to<JsonArray>();
  for (int k = n - 1; k >= 0; k--) {                 // answer oldest to newest
    const Reading &r = ring_at(picked[k]);
    JsonObject o = arr.add<JsonObject>();
    o["seq"] = r.seq;
    o["ts"] = (long long)r.ts;
    o["uptime_ms"] = r.uptimeMs;
    o["temp_c"] = r.tempC;
  }
  doc["result"]["count"] = n;
  send_ok(tid, doc);
}

static void handle_task(const char *raw)
{
  JsonDocument task;
  DeserializationError err = deserializeJson(task, raw);
  if (err) { send_error(nullptr, "invalid json"); return; }
  if (!task.is<JsonObject>()) { send_error(nullptr, "task is not an object"); return; }

  if (!task["tid"].is<const char *>()) { send_error(nullptr, "missing or invalid tid"); return; }
  const char *tid = task["tid"];
  if (strlen(tid) >= TID_MAX_BYTES) { send_error(nullptr, "tid too long"); return; }

  if (!task["op"].is<const char *>()) { send_error(tid, "missing or invalid op"); return; }
  const char *op = task["op"];
  JsonVariantConst args = task["args"];

  Serial.printf("[TASK] %s op=%s\n", tid, op);

  if (strcmp(op, "ping") == 0) {
    JsonDocument doc;
    start_answer(doc, tid, true, now_ms());
    doc["result"]["pong"] = true;
    send_ok(tid, doc);

  } else if (strcmp(op, "reading") == 0) {
    if (!haveLastTemp) { send_error(tid, "no valid reading yet"); return; }
    JsonDocument doc;
    start_answer(doc, tid, true, now_ms());
    doc["result"]["temp_c"] = lastTemp;
    send_ok(tid, doc);

  } else if (strcmp(op, "sum") == 0) {
    if (!args.is<JsonObjectConst>()) { send_error(tid, "args missing"); return; }
    if (!args["nums"].is<JsonArrayConst>()) { send_error(tid, "args.nums must be an array"); return; }
    bool allInt = true;
    long long isum = 0;
    double dsum = 0;
    for (JsonVariantConst v : args["nums"].as<JsonArrayConst>()) {
      if (v.is<long long>())   { isum += v.as<long long>(); dsum += v.as<long long>(); }
      else if (v.is<double>()) { allInt = false; dsum += v.as<double>(); }
      else { send_error(tid, "args.nums must contain only numbers"); return; }
    }
    JsonDocument doc;
    start_answer(doc, tid, true, now_ms());
    if (allInt) doc["result"]["sum"] = isum;
    else        doc["result"]["sum"] = dsum;
    send_ok(tid, doc);

  } else if (strcmp(op, "time") == 0) {
    int64_t ts = now_ms();
    if (ts == 0) { send_error(tid, "clock not synced"); return; }
    JsonDocument doc;
    start_answer(doc, tid, true, ts);
    doc["result"]["ts"] = (long long)ts;
    send_ok(tid, doc);

  } else if (strcmp(op, "at") == 0) {
    if (!args.is<JsonObjectConst>()) { send_error(tid, "args missing"); return; }
    if (!args["at_ms"].is<long long>() && !args["at_ms"].is<double>()) {
      send_error(tid, "args.at_ms must be a number");
      return;
    }
    if (now_ms() == 0) { send_error(tid, "clock not synced"); return; }
    int64_t atMs = args["at_ms"].as<long long>();
    if (now_ms() >= atMs) { answer_at(tid); return; }       // already due: measure now
    for (int i = 0; i < PENDING_AT_LEN; i++) {
      if (pendingAt[i].used) continue;
      pendingAt[i].used = true;
      pendingAt[i].atMs = atMs;
      snprintf(pendingAt[i].tid, sizeof(pendingAt[i].tid), "%s", tid);
      return;                                                // answered later by pending_at_service
    }
    send_error(tid, "too many pending at tasks");

  } else if (strcmp(op, "count") == 0) {
    if (!havePublished) { send_error(tid, "no telemetry published yet"); return; }
    JsonDocument doc;
    start_answer(doc, tid, true, now_ms());
    doc["result"]["seq"] = lastPublishedSeq;
    send_ok(tid, doc);

  } else if (strcmp(op, "history") == 0) {
    if (!args.is<JsonObjectConst>()) { send_error(tid, "args missing"); return; }
    handle_history(tid, args);

  } else {
    send_error(tid, "unknown op");
  }
}

// PubSubClient hands us its own receive buffer, and publishing from inside the
// callback would overwrite it. So the callback only copies the message into a
// queue; handle_task runs later from loop().
static void on_message(char *topic, byte *payload, unsigned int len)
{
  if (strcmp(topic, topicPenalty) == 0) {
    Serial.printf("[PENALTY] %.*s\n", (int)len, (const char *)payload);
    return;
  }
  if (strcmp(topic, topicTask) != 0) return;
  if (len >= TASK_MAX_BYTES || qCount >= TASK_QUEUE_LEN) {
    Serial.println("[TASK] dropped (too long or queue full)");
    return;
  }
  int tail = (qHead + qCount) % TASK_QUEUE_LEN;
  memcpy(taskQueue[tail], payload, len);
  taskQueue[tail][len] = '\0';
  qCount++;
}

static void task_service()
{
  while (qCount > 0) {
    char *raw = taskQueue[qHead];
    handle_task(raw);
    qHead = (qHead + 1) % TASK_QUEUE_LEN;
    qCount--;
  }
  pending_at_service();
}

// ===========================================================================
// Stage 4: connection state machine
// WIFI_DOWN -> WIFI_UP -> MQTT_UP, no blocking waits, exponential backoff.
// ===========================================================================

enum NetState { WIFI_DOWN, WIFI_UP, MQTT_UP };

static NetState netState = WIFI_DOWN;
static bool     wifiTrying = false;
static uint32_t wifiTryStart = 0;
static uint8_t  retryAttempt = 0;
static uint32_t nextRetryAt = 0;

// 1, 2, 4, 8, 16, 32 seconds, then stays at 32. Plus 0..500 ms of jitter.
static uint32_t backoff_ms(uint8_t attempt)
{
  static const uint32_t steps[] = {1, 2, 4, 8, 16, 32};
  uint8_t i = attempt > 5 ? 5 : attempt;
  return steps[i] * 1000UL + (uint32_t)random(0, 501);
}

static bool due(uint32_t at) { return (int32_t)(millis() - at) >= 0; }

static void enter_wifi_down()
{
  Serial.println("[NET] WIFI_DOWN");
  netLink.stop();
  netState = WIFI_DOWN;
  wifiTrying = false;
  retryAttempt = 0;
  nextRetryAt = millis();
}

// One MQTT attempt. After every successful connect the subscriptions and the
// retained status have to be redone: the session starts empty each time.
static bool mqtt_try()
{
  Serial.printf("[MQTT] connecting to %s:%d ... ", MQTT_BROKER, MQTT_PORT);
  if (!broker.connect(deviceId)) {
    Serial.printf("failed (state %d)\n", broker.state());
    return false;
  }
  Serial.println("connected");
  qCount = 0;                                    // stale tasks from the old session are useless
  broker.subscribe(topicTask);
  broker.subscribe(topicPenalty);
  publish_status();
  return true;
}

static void net_service()
{
  bool wifiOk = (WiFi.status() == WL_CONNECTED);
  if (!wifiOk && netState != WIFI_DOWN) enter_wifi_down();

  switch (netState) {
    case WIFI_DOWN:
      if (wifiOk) {
        netState = WIFI_UP;
        wifiTrying = false;
        retryAttempt = 0;
        nextRetryAt = millis();
        Serial.printf("[NET] WIFI_UP, ip %s\n", WiFi.localIP().toString().c_str());
        start_sntp();
      } else if (wifiTrying) {
        if (millis() - wifiTryStart >= WIFI_ATTEMPT_MS) {
          wifiTrying = false;
          WiFi.disconnect();
          uint32_t wait = backoff_ms(retryAttempt++);
          nextRetryAt = millis() + wait;
          Serial.printf("[NET] WiFi attempt failed, retry in %lu ms\n", (unsigned long)wait);
        }
      } else if (due(nextRetryAt)) {
        Serial.println("[NET] WiFi.begin");
        WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
        wifiTrying = true;
        wifiTryStart = millis();
      }
      break;

    case WIFI_UP:
      if (broker.connected()) {
        netState = MQTT_UP;
      } else if (due(nextRetryAt)) {
        if (mqtt_try()) {
          netState = MQTT_UP;
          retryAttempt = 0;
          Serial.println("[NET] MQTT_UP");
        } else {
          uint32_t wait = backoff_ms(retryAttempt++);
          nextRetryAt = millis() + wait;
          Serial.printf("[MQTT] retry in %lu ms\n", (unsigned long)wait);
        }
      }
      break;

    case MQTT_UP:
      if (!broker.connected()) {
        Serial.println("[NET] broker lost, back to WIFI_UP");
        netState = WIFI_UP;
        retryAttempt = 0;
        nextRetryAt = millis() + backoff_ms(retryAttempt++);
      } else {
        broker.loop();
      }
      break;
  }
}

// ===========================================================================
// Arduino entry points
// ===========================================================================

void setup()
{
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);          // never block on a USB port nobody is reading
  delay(1000);
  Serial.println("Project 4 starting");

  build_identity();

  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);      // the state machine owns reconnects

  sensor.setType(11);                // DHT11

  broker.setServer(MQTT_BROKER, MQTT_PORT);
  broker.setBufferSize(MQTT_BUFFER_BYTES);
  broker.setKeepAlive(15);
  broker.setSocketTimeout(3);
  broker.setCallback(on_message);
  netLink.setTimeout(3);

  enter_wifi_down();
}

void loop()
{
  net_service();
  log_sync_once();

  if (netState == MQTT_UP) task_service();   // tasks first: they have a 2 s deadline
  sample_service();                          // measures even while offline
  if (netState == MQTT_UP) flush_service();
}
