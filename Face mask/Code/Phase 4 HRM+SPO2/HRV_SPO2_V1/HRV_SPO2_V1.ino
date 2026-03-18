#include <Wire.h>
#include "MAX30100_PulseOximeter.h"

#define REPORTING_PERIOD_MS 1000
#define AVERAGE_DURATION_MS 30000

PulseOximeter pox;

uint32_t tsLastReport = 0;
uint32_t avgStartTime = 0;

float hrSum = 0;
float spo2Sum = 0;
int validSamples = 0;

bool averagingStarted = false;
int consecutiveValidCount = 0;

void onBeatDetected() {
  Serial.println("Beat!!!");
}

void setup() {
  Serial.begin(115200);
  delay(2000);

  if (!pox.begin()) {
    Serial.println("FAILED");
    for (;;);
  } else {
    Serial.println("SUCCESS");
  }

  pox.setIRLedCurrent(MAX30100_LED_CURR_7_6MA);
  pox.setOnBeatDetectedCallback(onBeatDetected);
}

void loop() {
  pox.update();

  if (millis() - tsLastReport >= REPORTING_PERIOD_MS) {

    float heartRate = pox.getHeartRate();
    float spo2 = pox.getSpO2();

    Serial.print("HR: ");
    Serial.print(heartRate);
    Serial.print(" | SpO2: ");
    Serial.println(spo2);

    if (heartRate > 0 && spo2 > 0) {
      consecutiveValidCount++;
    } else {
      consecutiveValidCount = 0;
      averagingStarted = false;
      validSamples = 0;
      hrSum = 0;
      spo2Sum = 0;
    }

    if (!averagingStarted && consecutiveValidCount >= 3) {
      averagingStarted = true;
      avgStartTime = millis();
      hrSum = 0;
      spo2Sum = 0;
      validSamples = 0;
      Serial.println("Averaging started...");
    }

    if (averagingStarted) {
      hrSum += heartRate;
      spo2Sum += spo2;
      validSamples++;

      if (millis() - avgStartTime >= AVERAGE_DURATION_MS) {
        float avgHR = hrSum / validSamples;
        float avgSpO2 = spo2Sum / validSamples;

        Serial.println("----- 30 Second Average -----");
        Serial.print("Average HR: ");
        Serial.println(avgHR);
        Serial.print("Average SpO2: ");
        Serial.println(avgSpO2);
        Serial.println("-----------------------------");

        averagingStarted = false;
        consecutiveValidCount = 0;
        validSamples = 0;
        hrSum = 0;
        spo2Sum = 0;
      }
    }

    tsLastReport = millis();
  }
}