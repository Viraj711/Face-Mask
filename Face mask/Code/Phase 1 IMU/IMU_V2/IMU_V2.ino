#include <WiFi.h>
#include <Wire.h>
#include "MPU6050.h"
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>

/* ========== WIFI ========== */
const char* ssid = "Robofunlab_2.4";
const char* password = "#$Rfl25*";

/* ========== MPU ========== */
MPU6050 mpu;

/* ========== SERVER ========== */
AsyncWebServer server(80);

/* ========== SLEEP CONFIG ========== */
#define SAMPLE_RATE_HZ 25
#define EPOCH_SECONDS 30
#define SAMPLES_PER_EPOCH (SAMPLE_RATE_HZ * EPOCH_SECONDS)

#define ACTIVITY_HEAVY_TH 0.08
#define ACTIVITY_LIGHT_TH 0.015

float accMag[SAMPLES_PER_EPOCH];
int sampleIndex = 0;
unsigned long lastSampleTime = 0;

int noActivityEpochs = 0;

/* ========== COUNTERS ========== */
int awakeEpochs = 0;
int lightEpochs = 0;
int deepEpochs  = 0;

/* ========== UTILS ========== */
float magnitude(float x, float y, float z) {
  return sqrt(x*x + y*y + z*z);
}

float variance(float* data, int len) {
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

/* ========== HTML (NO JS) ========== */
/* ========== HTML (NO JS) ========== */
const char index_html[] PROGMEM = R"HTML(
<!DOCTYPE html>
<html>
<head>
  <meta charset="utf-8">
  <title>ESP32 Sleep Tracker</title>

  <style>
    #pieChart {
      max-width: 500px;
      max-height: 500px;
      margin: auto;
    }
  </style>
</head>

<body style="text-align:center;font-family:Arial;">
  <h2>ESP32 Sleep Tracking Dashboard</h2>

  <canvas id="pieChart"></canvas>

  <script src="https://cdn.jsdelivr.net/npm/chart.js"></script>
  <script src="/script.js"></script>
</body>
</html>
)HTML";

/* ========== JAVASCRIPT (SEPARATE) ========== */
const char script_js[] PROGMEM = R"JS(
document.addEventListener("DOMContentLoaded", function () {

  var canvas = document.getElementById('pieChart');
  if (!canvas) {
    console.error("Canvas not found");
    return;
  }

  var ctx = canvas.getContext('2d');

  var chart = new Chart(ctx, {
    type: 'pie',
    data: {
      labels: ['Awake', 'Light Sleep', 'Deep Sleep'],
      datasets: [{
        data: [1, 1, 1],
        backgroundColor: ['#ff4d4d', '#ffd11a', '#3399ff']
      }]
    }
  });

  function updateChart() {
    var xhr = new XMLHttpRequest();
    xhr.open("GET", "/data", true);
    xhr.onload = function () {
      if (xhr.status === 200) {
        var d = JSON.parse(xhr.responseText);
        chart.data.datasets[0].data = [
          d.awake,
          d.light,
          d.deep
        ];
        chart.update();
      }
    };
    xhr.send();
  }

  updateChart();                 // first update immediately
  setInterval(updateChart, 5000);
});
)JS";
/* ========== SETUP ========== */
void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);

  mpu.initialize();
  if (!mpu.testConnection()) {
    Serial.println("❌ MPU6050 failed");
    while (1);
  }

  WiFi.begin(ssid, password);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println("\n✅ WiFi connected");
  Serial.print("🌐 IP: ");
  Serial.println(WiFi.localIP());

  server.on("/", HTTP_GET, [](AsyncWebServerRequest *request) {
    request->send_P(200, "text/html", index_html);
  });

  server.on("/script.js", HTTP_GET, [](AsyncWebServerRequest *request) {
    request->send_P(200, "application/javascript", script_js);
  });

  server.on("/data", HTTP_GET, [](AsyncWebServerRequest *request) {
    String json = "{";
    json += "\"awake\":" + String(awakeEpochs) + ",";
    json += "\"light\":" + String(lightEpochs) + ",";
    json += "\"deep\":" + String(deepEpochs);
    json += "}";
    request->send(200, "application/json", json);
  });

  server.begin();
  Serial.println("🚀 Web server started");
}

/* ========== LOOP ========== */
void loop() {
  if (millis() - lastSampleTime >= (1000 / SAMPLE_RATE_HZ)) {
    lastSampleTime = millis();

    int16_t ax, ay, az;
    mpu.getAcceleration(&ax, &ay, &az);

    float axf = ax / 16384.0;
    float ayf = ay / 16384.0;
    float azf = az / 16384.0;

    accMag[sampleIndex++] = magnitude(axf, ayf, azf);

    if (sampleIndex >= SAMPLES_PER_EPOCH) {
      float activity = variance(accMag, SAMPLES_PER_EPOCH);

      if (activity > ACTIVITY_HEAVY_TH) {
        noActivityEpochs = 0;
        awakeEpochs++;
      }
      else if (activity < ACTIVITY_LIGHT_TH) {
        noActivityEpochs++;
        if (noActivityEpochs >= 5) deepEpochs++;
        else lightEpochs++;
      }
      else {
        noActivityEpochs = 0;
        lightEpochs++;
      }

      Serial.println("Epoch completed");
      sampleIndex = 0;
    }
  }
}