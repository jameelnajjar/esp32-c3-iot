#pragma once

// Shared configuration for the sensor board and the meter board.
// Credentials come from the earlier class projects. Confirm them against the
// card that came with the board before flashing if the broker rejects the login.

#define GROUP_NAME        "YOUR_GROUP"

// Submitted firmware joins the class AP. Lab tests on 21 Dec 2026 used
// Free-TAU / free-tau because YOUR_WIFI_SSID was unavailable.
#define WIFI_SSID         "YOUR_WIFI_SSID"
#define WIFI_PASS         "YOUR_WIFI_PASSWORD"

// Lab broker. Week 6 used the hostname "server". This week's prompt names
// "server.lan" on port 1884 (password) and 8883 (TLS, part 5).
#define MQTT_HOST         "server.lan"
#define MQTT_HOST_FALLBACK "server"
#define MQTT_PORT         1884
#define MQTT_PORT_TLS     8883
#define MQTT_PASS         "YOUR_MQTT_PASSWORD"

// YOUR_WIFI_SSID has no public internet. The class NTP name is "server".
// pool.ntp.org is the fallback if the board is tested on a public network.
#define NTP_HOST          "server"
#define NTP_HOST_FALLBACK "pool.ntp.org"

#define SERIAL_BAUD       115200

// Sensor board pins (ESP32-C3 Super Mini)
#define PIN_TOF_SDA       6
#define PIN_TOF_SCL       7
#define PIN_TOF_XSHUT     4     // VL53L0X XSHUT, driven low and held during deep sleep
#define PIN_LED_BLUE      8     // onboard LED, active LOW on the Super Mini
#define LED_ENABLE        1     // set to 0 to measure current with the blue LED forced off
#define PIN_BOOT          9     // BOOT button, pressed = LOW
#define PIN_DEEP_WAKE     3     // deep-sleep wake pin; jumper to GPIO 9 for mode C
#define PIN_SENSOR_TX     21    // UART0 TX, stage markers toward the meter

// Phase 3 mode: 'A' delay, 'B' light sleep, 'C' deep sleep.
#ifndef SENSOR_MODE
#define SENSOR_MODE       'C'
#endif

// Meter board pins
#define PIN_METER_SDA     6     // INA226 SDA
#define PIN_METER_SCL     7     // INA226 SCL
#define PIN_METER_RX      20    // UART1/Serial1 RX, stage markers from the sensor
#define PIN_METER_TX      21    // UART1 TX, unused by the sensor link

// Stage markers. The meter splits charge by these lines. Each marker starts with '#'.
#define MARK_MEASURE      "#measure"
#define MARK_WIFI         "#wifi"
#define MARK_MQTT         "#mqtt"
#define MARK_WAIT         "#wait"

// Spot decision. A reading strictly below 400 mm is occupied.
// A reading strictly above 500 mm is free. 400..500 keeps the previous state.
// A timeout or a range >= 8190 mm is treated as free.
#define OCCUPIED_BELOW_MM 400
#define FREE_ABOVE_MM     500
#define TOF_NO_TARGET_MM  8190

#define SAMPLE_PERIOD_MS  6000
#define PUBLISH_PERIOD_MS 30000

#define WIFI_ATTEMPT_MS   8000
#define MQTT_ATTEMPT_MS   5000
#define NTP_WAIT_MS       8000
#define MIN_VALID_EPOCH   1700000000L
