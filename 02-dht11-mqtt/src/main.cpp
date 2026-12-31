#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>

// WiFi
#define WIFI_SSID     "YOUR_WIFI_SSID"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"

// MQTT
#define MQTT_BROKER     "server"
#define MQTT_PORT       1883
#define MQTT_TOPIC      "project3/"
char mytopic[100];

// DHT11 data line. The number printed on the board next to the hole is the GPIO.
#define DHT_GPIO 4

// Timing
#define SAMPLE_PERIOD_MS      1000   // DHT11 minimum gap between two reads
#define REPORT_PERIOD_MS     10000   // one MQTT measurement every 10 seconds
#define BROKER_RETRY_MS       5000   // wait between broker reconnect attempts
#define WIFI_GIVE_UP_MS      20000   // reboot if the AP does not answer by then
#define PULSE_TIMEOUT_US       200   // longest DHT11 pulse is ~80us

// Error codes from read_DHT11
#define DHT_ERR_NO_START_LOW   -1
#define DHT_ERR_NO_START_HIGH  -2
#define DHT_ERR_BIT_LOW        -3
#define DHT_ERR_BIT_HIGH       -4
#define DHT_ERR_NO_STOP        -5

static WiFiClient     netLink;
static PubSubClient   broker(netLink);
static char           boardName[24];         // esp32-xx:xx:xx
static unsigned long  lastReportAt = 0;
static bool           haveReported = false;
static unsigned long  lastBrokerTryAt = 0;

int64_t read_DHT11(byte pin);

// ---------------------------------------------------------------------------
// Sensor
// ---------------------------------------------------------------------------

void sensor_setup()
{
  // Idle the line HIGH so the first start pulse has a clean falling edge.
  pinMode(DHT_GPIO, INPUT_PULLUP);
}

// Wait while the pin stays at `level`. Returns how long it stayed there in
// microseconds, or -1 if it did not change before `timeout`.
// micros() wraps every ~71 minutes. The subtraction is done on unsigned
// 32-bit values, so the difference is correct across the wrap.
static long measure_level(byte pin, byte level, long timeout = 2000000)
{
  long start = micros(), delta;
  do {
    delta = micros() - start;
    if (delta > timeout) return -1;
  } while (digitalRead(pin) == level);

  return delta;
}

// The 40 data bits plus the handshake around them. Timing here matters, so
// read_DHT11 runs this with interrupts masked.
static int64_t dht_exchange(byte pin)
{
  int64_t bits = 0;
  long width;

  // Line is pulled HIGH after release. DHT11 answers within 20-40us.
  width = measure_level(pin, HIGH, PULSE_TIMEOUT_US);
  if (width < 0) return DHT_ERR_NO_START_LOW;

  // Sensor acknowledges: LOW ~80us, then HIGH ~80us.
  width = measure_level(pin, LOW, PULSE_TIMEOUT_US);
  if (width < 60) return DHT_ERR_NO_START_LOW;
  width = measure_level(pin, HIGH, PULSE_TIMEOUT_US);
  if (width < 60) return DHT_ERR_NO_START_HIGH;

  // Each bit: LOW ~50us, then HIGH 26-28us for 0 or ~70us for 1.
  for (int i = 0; i < 40; i++) {
    width = measure_level(pin, LOW, PULSE_TIMEOUT_US);
    if (width < 40) return DHT_ERR_BIT_LOW;
    width = measure_level(pin, HIGH, PULSE_TIMEOUT_US);
    if (width < 20) return DHT_ERR_BIT_HIGH;

    bits <<= 1;
    if (width > 40) bits |= 1;
  }

  // Stop: LOW ~50us, then the line is released.
  width = measure_level(pin, LOW, PULSE_TIMEOUT_US);
  if (width < 40) return DHT_ERR_NO_STOP;

  return bits;
}

// Do not call more often than once per second.
// Negative return value = error.
int64_t read_DHT11(byte pin)
{
  // Start request: hold LOW >18ms, then release.
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
  delay(19);
  digitalWrite(pin, HIGH);
  pinMode(pin, INPUT_PULLUP);

  // Single core: a WiFi interrupt in the middle of a pulse stretches the
  // measured width. Mask interrupts for the ~5ms exchange only.
  static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
  portENTER_CRITICAL(&guard);
  int64_t frame = dht_exchange(pin);
  portEXIT_CRITICAL(&guard);

  return frame;
}

// ---------------------------------------------------------------------------
// Network
// ---------------------------------------------------------------------------

void wifi_setup()
{
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.printf("Joining %s", WIFI_SSID);
  unsigned long begunAt = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - begunAt > WIFI_GIVE_UP_MS) {
      Serial.println();
      Serial.println("No WiFi after 20s, rebooting");
      ESP.restart();
    }
    delay(500);
    Serial.print('.');
  }
  Serial.println();

  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());
  Serial.print("MAC address: ");
  Serial.println(WiFi.macAddress());
}

// One connection attempt. On success, announce ourselves on mytopic.
static bool broker_connect()
{
  lastBrokerTryAt = millis();
  Serial.printf("MQTT %s:%d as %s -> ", MQTT_BROKER, MQTT_PORT, boardName);

  if (!broker.connect(boardName)) {
    Serial.printf("no connection (state %d)\n", broker.state());
    return false;
  }
  Serial.println("connected");

  if (broker.publish(mytopic, "Hello"))
    Serial.printf("Sent Hello on %s\n", mytopic);
  else
    Serial.println("Could not send Hello");
  return true;
}

void mqtt_setup()
{
  // Boards are 48:F6:EE:xx:xx:xx. The client id keeps the last three bytes.
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(boardName, sizeof(boardName), "esp32-%02X:%02X:%02X", mac[3], mac[4], mac[5]);
  snprintf(mytopic, sizeof(mytopic), "%s%s", MQTT_TOPIC, boardName);
  Serial.printf("Client id %s, topic %s\n", boardName, mytopic);

  broker.setServer(MQTT_BROKER, MQTT_PORT);

  int attempt = 0;
  while (!broker_connect() && ++attempt < 3)
    delay(2000);
}

// Keep the session alive and reconnect after a drop, at most once per BROKER_RETRY_MS.
static void broker_service()
{
  if (!broker.connected() && millis() - lastBrokerTryAt >= BROKER_RETRY_MS)
    broker_connect();
  broker.loop();
}

// ---------------------------------------------------------------------------
// Measurement
// ---------------------------------------------------------------------------

static void report(float humidity, float temperature)
{
  if (haveReported && millis() - lastReportAt < REPORT_PERIOD_MS) return;

  if (!broker.connected()) {
    Serial.println("Broker offline, reading not sent");
    return;
  }

  char text[64];
  snprintf(text, sizeof(text), "humidity=%.1f temperature=%.1f", humidity, temperature);
  if (!broker.publish(mytopic, text)) {
    Serial.println("Publish failed, will retry on next good reading");
    return;
  }

  lastReportAt = millis();
  haveReported = true;
  Serial.printf("Sent on %s: %s\n", mytopic, text);
}

void sensor_loop()
{
  int64_t frame = read_DHT11(DHT_GPIO);
  if (frame < 0) {
    Serial.printf("Read error %d\n", (int)frame);
    return;
  }

  // Five bytes, most significant first.
  byte hu_whole = frame >> 32, hu_frac = frame >> 24,
       te_whole = frame >> 16, te_frac = frame >> 8,
       checksum = frame;

  // byte arithmetic wraps at 256, same as the checksum the sensor computed
  byte sum = hu_whole + hu_frac + te_whole + te_frac;

  // Fraction bytes hold tenths. Bit 7 of the temperature fraction is a minus sign.
  float humidity    = hu_whole + hu_frac / 10.0f;
  float temperature = te_whole + (te_frac & 0x7F) / 10.0f;
  if (te_frac & 0x80) temperature = -temperature;

  Serial.printf("Humidity = %.1f%%, Temp = %.1fC, Checksum ", humidity, temperature);
  if (sum != checksum) {
    Serial.printf("Error (%d vs. %d)\n", sum, checksum);
    return;   // a corrupted frame is never published
  }
  Serial.println("OK");

  report(humidity, temperature);
}

// ---------------------------------------------------------------------------
// Arduino entry points
// ---------------------------------------------------------------------------

void setup()
{
  Serial.begin(115200);
  delay(1500);   // let the USB serial monitor attach before the first line
  Serial.println("Hello from ESP32-C3");

  wifi_setup();
  mqtt_setup();
  sensor_setup();
}

void loop()
{
  delay(SAMPLE_PERIOD_MS);
  broker_service();
  sensor_loop();
}
