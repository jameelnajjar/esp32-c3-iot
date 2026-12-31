# ESP32-C3 IoT projects

Firmware written for the Internet of Things course at Tel Aviv University (Arduino framework, PlatformIO).
The work was done in pairs.

| Folder | What it does |
|--------|--------------|
| `01-optical-tachometer` | Measures fan RPM with a light sensor: start-up calibration and hysteresis thresholds. |
| `02-dht11-mqtt` | Reads a DHT11 from its wire protocol (no sensor library) and publishes over MQTT. |
| `03-mqtt-telemetry-node` | Telemetry node with JSON tasks, offline buffering and reconnect with backoff. |
| `04-mqtt-tls-https` | MQTT with password authentication, TLS with CA and host-name checks, and an HTTPS client. |
| `05-parking-sensor-power` | Parking-spot sensor (VL53L0X) and an INA226 current meter comparing sleep modes. |
| `06-ble-proximity` | Two boards that find each other over BLE. |

## Build

Fill in your own Wi-Fi, MQTT and certificate values (the `YOUR_...` placeholders), then run
`pio run -t upload` inside a project folder.
