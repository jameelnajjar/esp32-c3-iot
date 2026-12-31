#include <Arduino.h>

// --- Hardware & Configuration Pins ---
#define ADC_PIN 1           // GPIO1 on ESP32-C3 SuperMini (ADC1 Channel 1)
#define NUM_BLADES 2        // Number of fan blades (adjust to your fan)
#define REPORT_INTERVAL_MS 2000 // Print RPM every 2 seconds

// --- State Machine & Adaptive Thresholds ---
int thresholdHigh = 1650;   // Reset threshold (Light state)
int thresholdLow  = 1450;   // Trigger threshold (Dark/Shadow state)

bool isBlocked = false;
volatile unsigned long pulseCount = 0;

// Timing Variables
unsigned long lastReportTime = 0;

/**
 * Perform automatic calibration at startup.
 * Measures ambient unblocked light and sets tight adaptive thresholds.
 * For fast fan blades, shadow dips are shallow due to slow LDR rise time,
 * so thresholds are set near ambient level (85% and 70%).
 */
void calibrateLightSensor() {
    Serial.println("--- Starting LDR Calibration ---");
    Serial.println("Ensure sensor is UNBLOCKED from ambient light...");
    delay(500);

    long sum = 0;
    const int samples = 200;
    for (int i = 0; i < samples; i++) {
        sum += analogRead(ADC_PIN);
        delay(5);
    }
    int ambientLight = sum / samples;

    // Fast blades cause small voltage dips. Setting thresholds close to ambient:
    // thresholdHigh (85% of ambient): Returns to "unblocked" state
    // thresholdLow  (70% of ambient): Detects blade shadow pass
    thresholdHigh = (int)(ambientLight * 0.85);
    thresholdLow  = (int)(ambientLight * 0.70);

    Serial.print("Calibrated Ambient ADC Baseline: ");
    Serial.println(ambientLight);
    Serial.print("Threshold HIGH (Unblocked / Reset): ");
    Serial.println(thresholdHigh);
    Serial.print("Threshold LOW  (Blocked / Trigger): ");
    Serial.println(thresholdLow);
    Serial.println("--- Calibration Complete ---\n");
}

void setup() {
    Serial.begin(115200);
    delay(1000); // Allow serial monitor to open

    // Configure 11dB attenuation for 0V - ~3.1V measuring range
    analogSetAttenuation(ADC_11db);

    calibrateLightSensor();

    lastReportTime = millis();
}

void loop() {
    unsigned long currentMillis = millis();

    // 1. High-frequency non-blocking sampling
    int rawValue = analogRead(ADC_PIN);

    // Hysteresis State Machine (Schmitt Trigger Logic)
    if (!isBlocked && rawValue < thresholdLow) {
        // Transition: Light -> Dark (Blade shadow detected)
        isBlocked = true;
        pulseCount++;
    } 
    else if (isBlocked && rawValue > thresholdHigh) {
        // Transition: Dark -> Light (Blade cleared)
        isBlocked = false;
    }

    // 2. Non-blocking reporting window
    if (currentMillis - lastReportTime >= REPORT_INTERVAL_MS) {
        unsigned long elapsedMs = currentMillis - lastReportTime;

        // Atomically snapshot and reset pulse count
        unsigned long pulses = pulseCount;
        pulseCount = 0;
        lastReportTime = currentMillis;

        // Calculate RPM: (pulses / NUM_BLADES) * (60,000 ms / elapsedMs)
        float rpm = ((float)pulses / (float)NUM_BLADES) * (60000.0f / (float)elapsedMs);

        Serial.print("Pulses in window: ");
        Serial.print(pulses);
        Serial.print(" | Measured Speed: ");
        Serial.print(rpm, 2);
        Serial.println(" RPM");
    }
}