// Project 6 - MQTT with a password, TLS, and HTTPS
//
// One file, three parts - choose with PART below:
//   1 = MQTT over plain TCP to server:1884, username + password
//   2 = MQTT over TLS to server:8883, verified with the course CA
//   3 = HTTPS GET to a public API (Open-Meteo), verified with a public root CA
// The four "break TLS" experiments of part 2 are chosen with EXPERIMENT.
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <time.h>
#include <sys/time.h>

// ---- Fill these in ----
#define WIFI_SSID   "YOUR_WIFI_SSID"
#define WIFI_PASS   "YOUR_WIFI_PASSWORD"
// Part 3 needs internet: phone hotspot (2.4 GHz)
#define NET_SSID    "YOUR_WIFI_SSID"
#define NET_PASS    "YOUR_WIFI_PASSWORD"
#define BOARD_ID    "c3-xxxxxx"
#define MQTT_PASS   "YOUR_MQTT_PASSWORD"
#define BROKER_HOST "server"             // EXP_IP connects to the address this name resolves to instead

// Select what to run: 1 = plaintext :1884, 2 = TLS :8883, 3 = HTTPS to the internet
#define PART 2

// Part 2 experiments (enable ONE at a time, document the result in readme):
//   EXP_NONE, EXP_IP, EXP_WRONG_CA, EXP_NO_NTP, EXP_INSECURE
#define EXP_NONE 0
#define EXP_IP 1
#define EXP_WRONG_CA 2
#define EXP_NO_NTP 3
#define EXP_INSECURE 4
#define EXPERIMENT EXP_NONE

// Course CA from http://server/ca.crt (download it over a channel you can trust!)
const char *COURSE_CA = R"EOF(
-----BEGIN CERTIFICATE-----
PASTE YOUR BROKER CA CERTIFICATE HERE
-----END CERTIFICATE-----
)EOF";

// Root CA of the public API site (exported from browser: lock -> certificate -> chain)
const char *API_ROOT_CA = R"EOF(
-----BEGIN CERTIFICATE-----
MIIFazCCA1OgAwIBAgIRAIIQz7DSQONZRGPgu2OCiwAwDQYJKoZIhvcNAQELBQAw
TzELMAkGA1UEBhMCVVMxKTAnBgNVBAoTIEludGVybmV0IFNlY3VyaXR5IFJlc2Vh
cmNoIEdyb3VwMRUwEwYDVQQDEwxJU1JHIFJvb3QgWDEwHhcNMTUwNjA0MTEwNDM4
WhcNMzUwNjA0MTEwNDM4WjBPMQswCQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJu
ZXQgU2VjdXJpdHkgUmVzZWFyY2ggR3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBY
MTCCAiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoCggIBAK3oJHP0FDfzm54rVygc
h77ct984kIxuPOZXoHj3dcKi/vVqbvYATyjb3miGbESTtrFj/RQSa78f0uoxmyF+
0TM8ukj13Xnfs7j/EvEhmkvBioZxaUpmZmyPfjxwv60pIgbz5MDmgK7iS4+3mX6U
A5/TR5d8mUgjU+g4rk8Kb4Mu0UlXjIB0ttov0DiNewNwIRt18jA8+o+u3dpjq+sW
T8KOEUt+zwvo/7V3LvSye0rgTBIlDHCNAymg4VMk7BPZ7hm/ELNKjD+Jo2FR3qyH
B5T0Y3HsLuJvW5iB4YlcNHlsdu87kGJ55tukmi8mxdAQ4Q7e2RCOFvu396j3x+UC
B5iPNgiV5+I3lg02dZ77DnKxHZu8A/lJBdiB3QW0KtZB6awBdpUKD9jf1b0SHzUv
KBds0pjBqAlkd25HN7rOrFleaJ1/ctaJxQZBKT5ZPt0m9STJEadao0xAH0ahmbWn
OlFuhjuefXKnEgV4We0+UXgVCwOPjdAvBbI+e0ocS3MFEvzG6uBQE3xDk3SzynTn
jh8BCNAw1FtxNrQHusEwMFxIt4I7mKZ9YIqioymCzLq9gwQbooMDQaHWBfEbwrbw
qHyGO0aoSCqI3Haadr8faqU9GY/rOPNk3sgrDQoo//fb4hVC1CLQJ13hef4Y53CI
rU7m2Ys6xt0nUW7/vGT1M0NPAgMBAAGjQjBAMA4GA1UdDwEB/wQEAwIBBjAPBgNV
HRMBAf8EBTADAQH/MB0GA1UdDgQWBBR5tFnme7bl5AFzgAiIyBpY9umbbjANBgkq
hkiG9w0BAQsFAAOCAgEAVR9YqbyyqFDQDLHYGmkgJykIrGF1XIpu+ILlaS/V9lZL
ubhzEFnTIZd+50xx+7LSYK05qAvqFyFWhfFQDlnrzuBZ6brJFe+GnY+EgPbk6ZGQ
3BebYhtF8GaV0nxvwuo77x/Py9auJ/GpsMiu/X1+mvoiBOv/2X/qkSsisRcOj/KK
NFtY2PwByVS5uCbMiogziUwthDyC3+6WVwW6LLv3xLfHTjuCvjHIInNzktHCgKQ5
ORAzI4JMPJ+GslWYHb4phowim57iaztXOoJwTdwJx4nLCgdNbOhdjsnvzqvHu7Ur
TkXWStAmzOVyyghqpZXjFaH3pO3JLF+l+/+sKAIuvtd7u+Nxe5AW0wdeRlN8NwdC
jNPElpzVmbUq4JUagEiuTDkHzsxHpFKVK7q4+63SM1N95R1NbdWhscdCb+ZAJzVc
oyi3B43njTOQ5yOf+1CceWxG1bQVs5ZufpsMljq4Ui0/1lvh+wjChP4kqKOJ2qxq
4RgqsahDYVvTH9w7jXbyLeiNdd8XM2w9U/t7y0Ff/9yi0GE44Za4rF2LN9d11TPA
mRGunUHBcnWEvgJBQl9nJEiU0Zsnvgc/ubhPgXRR4Xq37Z0j4r7g1SgEEzwxA57d
emyPxgcYxn/eR44/KJ4EBs+lVDR3veyJm+kXQ99b21/+jh5Xos1AnX5iItreGCc=
-----END CERTIFICATE-----
)EOF";

WiFiClient plainClient;
WiFiClientSecure secureClient;
PubSubClient mqtt;

String statusTopic = String("project6/") + BOARD_ID + "/status";
unsigned long lastPub = 0;

void connectWifi(const char *ssid = WIFI_SSID, const char *pass = WIFI_PASS)
{
    WiFi.begin(ssid, pass);
    uint32_t attemptStart = millis();
    while (WiFi.status() != WL_CONNECTED)
    {
        delay(300);
        Serial.print(".");
        // Some failures (e.g. disconnect reason 39, TIMEOUT) are not among the reasons the
        // WiFi core reconnects on, so this loop would wait forever. Start a fresh attempt
        // ourselves after 10 s.
        if (millis() - attemptStart >= 10000)
        {
            WiFi.disconnect();
            delay(200);
            WiFi.begin(ssid, pass);
            attemptStart = millis();
        }
    }
    Serial.printf("\nWiFi OK, IP=%s\n", WiFi.localIP().toString().c_str());
}

void syncTime()
{
    configTime(0, 0, "server", "pool.ntp.org"); // class AP has no internet: try the class server first
    time_t now = 0;
    while (now < 1700000000)
    {
        delay(300);
        time(&now);
    }
    Serial.printf("NTP OK: %ld\n", (long)now);
}

bool mqttConnect()
{
    uint32_t heapBefore = ESP.getFreeHeap();
    uint32_t t0 = millis();
    bool ok = mqtt.connect(BOARD_ID, BOARD_ID, MQTT_PASS);
    uint32_t dt = millis() - t0;
    Serial.printf("connect()=%d  time=%u ms  heap before=%u after=%u\n",
                  ok, dt, heapBefore, ESP.getFreeHeap());
    if (!ok)
    {
        char err[100];
        secureClient.lastError(err, sizeof(err));
        Serial.printf("mqtt state=%d tls error='%s'\n", mqtt.state(), err);
    }
    return ok;
}

void setupPart1()
{
    connectWifi();
    mqtt.setClient(plainClient);
    mqtt.setServer(BROKER_HOST, 1884);
}

void setupPart2()
{
    connectWifi();
#if EXPERIMENT != EXP_NO_NTP
    syncTime();
#else
    Serial.printf("NO NTP: system time before reset = %ld (clock survives soft reset)\n", (long)time(nullptr));
    struct timeval tv0 = {0, 0};
    settimeofday(&tv0, nullptr); // force 1970 to emulate a cold boot without NTP
    Serial.printf("NO NTP: system time forced to %ld\n", (long)time(nullptr));
#endif

#if EXPERIMENT == EXP_INSECURE
    secureClient.setInsecure();
#elif EXPERIMENT == EXP_WRONG_CA
    secureClient.setCACert(API_ROOT_CA);
#else
    secureClient.setCACert(COURSE_CA);
#endif

    mqtt.setClient(secureClient);
#if EXPERIMENT == EXP_IP
    IPAddress brokerIp;
    WiFi.hostByName(BROKER_HOST, brokerIp);
    Serial.printf("server resolves to %s, connecting by IP\n", brokerIp.toString().c_str());
    mqtt.setServer(brokerIp, 8883);
#else
    mqtt.setServer(BROKER_HOST, 8883);
#endif
}

void runPart3()
{
    connectWifi(NET_SSID, NET_PASS); // internet needed for this part
    syncTime();
    WiFiClientSecure c;
    c.setCACert(API_ROOT_CA);

    uint32_t t0 = millis();
    // Open-Meteo current weather; coordinates are Tel Aviv University campus (approx.)
    if (!c.connect("api.open-meteo.com", 443))
    {
        char err[100];
        c.lastError(err, sizeof(err));
        Serial.printf("TLS connect failed: %s\n", err);
        return;
    }
    Serial.printf("TLS handshake: %u ms\n", millis() - t0);

    c.print("GET /v1/forecast?latitude=32.1133&longitude=34.8044&current_weather=true HTTP/1.1\r\n"
            "Host: api.open-meteo.com\r\nConnection: close\r\n\r\n");
    // "Connection: close" makes the server hang up after the reply, which ends this loop.
    // read() returns -1 while nothing has arrived yet, so only read when data is waiting.
    String body;
    uint32_t readStart = millis();
    while ((c.connected() || c.available()) && millis() - readStart < 10000)
    {
        if (c.available())
            body += (char)c.read();
        else
            delay(1);
    }

    int cw = body.indexOf("\"current_weather\":{"); // skip the "current_weather_units" block
    int i = cw >= 0 ? body.indexOf("\"temperature\":", cw) : -1;
    if (i >= 0)
        Serial.printf("temperature = %s\n",
                      body.substring(i + 14, body.indexOf(',', i)).c_str());
    else
        Serial.println("temperature not found in response");
}

void setup()
{
    Serial.begin(115200);
    delay(2000);
#if PART == 1
    setupPart1();
#elif PART == 2
    setupPart2();
#else
    runPart3();
#endif
}

void loop()
{
#if PART != 3
    if (!mqtt.connected())
    {
        if (!mqttConnect())
        {
            delay(5000);
            return;
        }
    }
    mqtt.loop();
    if (millis() - lastPub >= 10000)
    {
        lastPub = millis();
        String msg = String("alive uptime=") + (millis() / 1000) + "s";
        mqtt.publish(statusTopic.c_str(), msg.c_str());
        Serial.printf("published to %s: %s\n", statusTopic.c_str(), msg.c_str());
    }
#endif
}
