#define MIC_PIN 34

/* ========== CONFIG ========== */
#define MIC_THRESHOLD 50
#define SAMPLE_DELAY 50            // ms (20 Hz)
#define WINDOW_SIZE 10             // 0.5 sec
#define MIN_ACTIVE_IN_WINDOW 3
#define EPOCH_SECONDS 30

#define SILENCE_WINDOWS_REQUIRED 2 // 3 × 0.5s = 1.5s silence

/* ========== VARIABLES ========== */
int windowCount = 0;
int activeCount = 0;

bool snoreOngoing = false;
int silenceWindows = 0;

int snoresInEpoch = 0;
bool snoring = false;

unsigned long epochStartTime = 0;

void setup() {
  Serial.begin(115200);
  delay(1000);

  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);

  epochStartTime = millis();
  Serial.println("Snore Detection with Debounce Started");
}

void loop() {
  int micValue = analogRead(MIC_PIN);
  Serial.println(micValue);

  // ---------- Window accumulation ----------
  if (micValue > MIC_THRESHOLD) {
    activeCount++;
  }
  windowCount++;

  // ---------- Window complete ----------
  if (windowCount >= WINDOW_SIZE) {

    bool windowHasSound = (activeCount >= MIN_ACTIVE_IN_WINDOW);

    // -------- Detect new snore --------
    if (windowHasSound && !snoreOngoing) {
      snoresInEpoch++;
      snoreOngoing = true;
      silenceWindows = 0;

      Serial.println("💤 Snore START");
    }

    // -------- Detect silence --------
    if (!windowHasSound && snoreOngoing) {
      silenceWindows++;

      if (silenceWindows >= SILENCE_WINDOWS_REQUIRED) {
        snoreOngoing = false;
        silenceWindows = 0;
        Serial.println("🔇 Snore END");
      }
    }

    // Reset window
    windowCount = 0;
    activeCount = 0;
  }

  // ---------- Epoch complete ----------
  if (millis() - epochStartTime >= (EPOCH_SECONDS * 1000)) {

    if (snoresInEpoch >= 7) {
      snoring = true;
    } else if (snoresInEpoch == 0) {
      snoring = false;
    }

    Serial.println("========== EPOCH END ==========");
    Serial.print("Snores detected: ");
    Serial.println(snoresInEpoch);
    Serial.print("Snoring: ");
    Serial.println(snoring ? "TRUE" : "FALSE");
    Serial.println("================================");

    // Reset epoch
    snoresInEpoch = 0;
    epochStartTime = millis();
  }

  delay(SAMPLE_DELAY);
}