#define MIC_PIN 34   // ADC pin connected to microphone

void setup() {
  Serial.begin(115200);
  delay(1000);

  // ESP32 ADC setup
  analogReadResolution(12);        // 12-bit resolution (0–4095)
  analogSetAttenuation(ADC_11db);  // Full range ~0–3.3V

  Serial.println("ESP32 Microphone Analog Read Started");
}

void loop() {
  int micValue = analogRead(MIC_PIN);
  Serial.println(micValue);

  delay(50); // ~100 samples per second
}