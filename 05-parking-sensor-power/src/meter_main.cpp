// Project 9, phase 2: meter board.
// The meter ESP32 is powered from USB. The sensor ESP32 is powered through the
// INA226 shunt, and its USB cable stays unplugged.
// Serial1 on GPIO 20 reads the sensor stage markers: #measure #wifi #mqtt #wait.

#include <Arduino.h>
#include <Wire.h>
#include <INA226.h>
#include "common.h"

static INA226 ina(0x40);

static float offset_mA = 0.0f;
static bool calibrated = false;

static uint32_t lastSampleUs = 0;
static uint32_t windowStartMs = 0;
static float windowSum_mA = 0.0f;
static float windowMin_mA = 0.0f;
static float windowMax_mA = 0.0f;
static uint32_t windowCount = 0;
static float windowBus_V = 0.0f;

static char stageName[16] = "boot";
static uint32_t stageStartMs = 0;
static float stageCharge_mAms = 0.0f;

static char lineBuf[80];
static size_t lineLen = 0;
static uint32_t uartBytes = 0;

static float readCurrent_mA() {
  float mA = ina.getCurrent_mA() - offset_mA;
  return mA;
}

static void printStageCharge() {
  uint32_t dt = millis() - stageStartMs;
  Serial.printf("stage %s  dt_ms=%lu  charge_mAms=%.1f\n",
                stageName, (unsigned long)dt, stageCharge_mAms);
}

static void beginStage(const char *name) {
  if (stageStartMs != 0) printStageCharge();
  strncpy(stageName, name, sizeof(stageName) - 1);
  stageName[sizeof(stageName) - 1] = '\0';
  stageStartMs = millis();
  stageCharge_mAms = 0.0f;
}

static void handleMarkerLine(char *line) {
  if (line[0] != '#') return;
  // Drop the leading '#'. The printed stage name stays short.
  beginStage(line + 1);
  Serial.printf("marker %s\n", line);
}

static void pollSensorUart() {
  while (Serial1.available() > 0) {
    char c = (char)Serial1.read();
    uartBytes++;
    if (c == '\r') continue;
    if (c == '\n') {
      lineBuf[lineLen] = '\0';
      if (lineLen > 0) handleMarkerLine(lineBuf);
      lineLen = 0;
      continue;
    }
    if (lineLen + 1 < sizeof(lineBuf)) {
      lineBuf[lineLen++] = c;
    } else {
      lineLen = 0;
    }
  }
}

static void calibrateOffset() {
  Serial.println("cal: keep IN- disconnected from the sensor");
  Serial.println("cal: measuring zero offset for 2 seconds");
  const int samples = 200;
  float sum = 0.0f;
  for (int i = 0; i < samples; i++) {
    sum += ina.getCurrent_mA();
    delay(10);
  }
  offset_mA = sum / samples;
  calibrated = true;
  Serial.printf("cal: offset_mA=%.3f\n", offset_mA);
  Serial.println("cal: reconnect the load side, sensor 3V3 from the distribution PCB");
}

static void pollUsbCommands() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == 'z' || c == 'Z') calibrateOffset();
  }
}

static void sampleOnce() {
  uint32_t nowUs = micros();
  float dt_ms = (lastSampleUs == 0) ? 0.0f : (nowUs - lastSampleUs) / 1000.0f;
  lastSampleUs = nowUs;

  float mA = readCurrent_mA();
  float bus = ina.getBusVoltage();

  if (dt_ms > 0.0f && dt_ms < 50.0f) {
    stageCharge_mAms += mA * dt_ms;
  }

  if (windowCount == 0) {
    windowMin_mA = mA;
    windowMax_mA = mA;
  } else {
    if (mA < windowMin_mA) windowMin_mA = mA;
    if (mA > windowMax_mA) windowMax_mA = mA;
  }
  windowSum_mA += mA;
  windowBus_V = bus;
  windowCount++;

  if (millis() - windowStartMs >= 100) {
    float avg = windowSum_mA / windowCount;
    Serial.printf("t_ms=%lu avg_mA=%.2f min_mA=%.2f max_mA=%.2f bus_V=%.3f shunt_mV=%.3f uart=%lu stage=%s\n",
                  (unsigned long)millis(), avg, windowMin_mA, windowMax_mA,
                  windowBus_V, ina.getShuntVoltage_mV(), (unsigned long)uartBytes, stageName);
    windowStartMs = millis();
    windowSum_mA = 0.0f;
    windowCount = 0;
  }
}

void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(300);
  Serial.println("meter: phase 2");
  Serial.println("meter: sensor USB must stay unplugged");

  Wire.begin(PIN_METER_SDA, PIN_METER_SCL);
  Wire.setTimeOut(50);
  Serial.print("i2c scan:");
  int found = 0;
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.printf(" 0x%02X", addr);
      found++;
    }
  }
  if (found == 0) Serial.print(" none");
  Serial.println();

  if (!ina.begin() || !ina.isConnected()) {
    Serial.println("ina: not found, check SDA=GPIO6 SCL=GPIO7 VCC GND");
  } else {
    // The library rejects 0.8192 A * 0.1 ohm because 81.92 mV is above its 81.90 mV limit.
    // 0.800 A keeps the 0.1 ohm shunt and is the pair the library documents as valid.
    int err = ina.setMaxCurrentShunt(0.800, 0.1, false);
    ina.setAverage(INA226_1_SAMPLE);
    ina.setBusVoltageConversionTime(INA226_140_us);
    ina.setShuntVoltageConversionTime(INA226_140_us);
    Serial.printf("ina: ready err=%d shunt=%.3f max_A=%.3f calibrated=%d\n",
                  err, ina.getShunt(), ina.getMaxCurrent(), ina.isCalibrated() ? 1 : 0);
  }

  pinMode(PIN_METER_RX, INPUT_PULLUP);
  Serial1.begin(SERIAL_BAUD, SERIAL_8N1, PIN_METER_RX, PIN_METER_TX);
  Serial.println("uart: listening on GPIO 20");
  stageStartMs = millis();
  windowStartMs = millis();
  lastSampleUs = micros();

  Serial.println("meter: sampling. type z only for a zero-offset calibration");
}

void loop() {
  pollUsbCommands();
  pollSensorUart();
  if (ina.isConnected()) sampleOnce();
}
