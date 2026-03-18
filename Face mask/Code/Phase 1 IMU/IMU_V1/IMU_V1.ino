#include <Wire.h>
#include "MPU6050.h"

MPU6050 mpu;

/* ------------ CONFIG ------------ */
#define SAMPLE_RATE_HZ 25
#define EPOCH_SECONDS 30
#define SAMPLES_PER_EPOCH (SAMPLE_RATE_HZ * EPOCH_SECONDS)

// Thresholds (TUNE THESE)
#define ACTIVITY_HEAVY_TH 0.08   // Awake
#define ACTIVITY_LIGHT_TH 0.015  // No activity threshold

/* -------------------------------- */

float accMag[SAMPLES_PER_EPOCH];
int sampleIndex = 0;
unsigned long lastSampleTime = 0;

int noActivityEpochCount = 0;
String sleepState = "AWAKE";

/* ---------- Utility ---------- */

float magnitude(float x, float y, float z) {
  return sqrt(x * x + y * y + z * z);
}

float variance(float *data, int len) {
  float mean = 0;
  for (int i = 0; i < len; i++) mean += data[i];
  mean /= len;

  float var = 0;
  for (int i = 0; i < len; i++) {
    float d = data[i] - mean;
    var += d * d;
  }
  return var / len;
}

/* ---------- Setup ---------- */

void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);

  mpu.initialize();
  if (!mpu.testConnection()) {
    Serial.println("❌ MPU6050 connection failed");
    while (1);
  }

  Serial.println("✅ MPU6050 connected");
  Serial.println("🛌 Phase-1 Sleep Tracking Started");
}

/* ---------- Main Loop ---------- */

void loop() {
  if (millis() - lastSampleTime >= (1000 / SAMPLE_RATE_HZ)) {
    lastSampleTime = millis();

    int16_t ax, ay, az;
    mpu.getAcceleration(&ax, &ay, &az);

    float axf = ax / 16384.0;
    float ayf = ay / 16384.0;
    float azf = az / 16384.0;

    accMag[sampleIndex] = magnitude(axf, ayf, azf);
    sampleIndex++;

    if (sampleIndex >= SAMPLES_PER_EPOCH) {
      float activity = variance(accMag, SAMPLES_PER_EPOCH);

      /* -------- YOUR LOGIC -------- */

      if (activity > ACTIVITY_HEAVY_TH) {
        sleepState = "AWAKE";
        noActivityEpochCount = 0;
      }
      else if (activity < ACTIVITY_LIGHT_TH) {
        noActivityEpochCount++;

        if (noActivityEpochCount >= 5) {
          sleepState = "DEEP";
        } else {
          sleepState = "LIGHT";
        }
      }
      else {
        sleepState = "LIGHT";
        noActivityEpochCount = 0;
      }

      /* -------- OUTPUT -------- */

      Serial.print("Epoch | Activity: ");
      Serial.print(activity, 4);
      Serial.print(" | No-Act Count: ");
      Serial.print(noActivityEpochCount);
      Serial.print(" | State: ");
      Serial.println(sleepState);

      sampleIndex = 0;
    }
  }
}