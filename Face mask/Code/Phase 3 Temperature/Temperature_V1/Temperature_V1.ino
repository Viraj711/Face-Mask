#include <OneWire.h>
#include <DallasTemperature.h>

/* ========== DS18B20 CONFIG ========== */
#define ONE_WIRE_BUS 4        // GPIO connected to DATA pin
#define READ_INTERVAL 30000   // 30 seconds in milliseconds

OneWire oneWire(ONE_WIRE_BUS);
DallasTemperature sensors(&oneWire);

/* ========== TIMING ========== */
unsigned long lastReadTime = 0;

void setup() {
  Serial.begin(115200);
  delay(1000);

  sensors.begin();

  Serial.println("DS18B20 Temperature Sensor Started");
}

void loop() {
  unsigned long currentMillis = millis();

  if (currentMillis - lastReadTime >= READ_INTERVAL) {
    lastReadTime = currentMillis;

    sensors.requestTemperatures();               // Request temperature
    float temperatureC = sensors.getTempCByIndex(0);

    if (temperatureC == DEVICE_DISCONNECTED_C) {
      Serial.println("❌ DS18B20 not detected!");
    } else {
      Serial.print("🌡 Temperature: ");
      Serial.print(temperatureC);
      Serial.println(" °C");
    }
  }
}