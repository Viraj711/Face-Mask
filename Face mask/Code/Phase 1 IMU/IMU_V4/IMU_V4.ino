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

/* ========== COUNTERS (EPOCHS) ========== */
int awakeEpochs = 0;
int lightEpochs = 0;
int deepEpochs  = 0;

/* ========== TIME TRACKING (SECONDS) ========== */
unsigned long awakeSeconds = 0;
unsigned long lightSeconds = 0;
unsigned long deepSeconds  = 0;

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

/* ========== HTML ========== */
const char index_html[] PROGMEM = R"HTML(
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<title>ESP32 Sleep Tracker</title>

<style>
  body {
    font-family: Arial;
    text-align: center;
  }

  .container {
    display: flex;
    justify-content: space-between;
    align-items: flex-start;
    padding: 20px;
  }

  .panel {
    width: 25%;
    text-align: left;
  }

  .panel p {
    font-size: 16px;
    margin: 8px 0;
  }

  #pieChart {
    max-width: 380px;
    max-height: 380px;
  }

  .center-panel {
    text-align: center;
  }

  button {
    padding: 10px 18px;
    font-size: 15px;
    margin-top: 10px;
    cursor: pointer;
  }

  input[type="date"] {
    padding: 8px;
    font-size: 15px;
    width: 100%;
  }
</style>
</head>

<body>
<h2>ESP32 Sleep Tracking Dashboard</h2>

<div class="container">

  <!-- LEFT PANEL -->
  <div class="panel">
    <p><b>Total Time:</b> <span id="total">00:00:00</span></p>
    <p><b>Total Sleep:</b> <span id="sleep">00:00:00</span></p>
    <p><b>Light Sleep:</b> <span id="light">00:00:00</span></p>
    <p><b>Deep Sleep:</b> <span id="deep">00:00:00</span></p>
    <p><b>Active:</b> <span id="awake">00:00:00</span></p>
  </div>

  <!-- CENTER PANEL -->
  <div class="center-panel">
    <canvas id="pieChart"></canvas><br>
    <button onclick="resetData()">RESET</button>
  </div>

  <!-- RIGHT PANEL -->
  <div class="panel">
    <p><b>Select Date:</b></p>
    <input type="date" id="datePicker">
    <button onclick="saveData()">SAVE DATA</button>
  </div>

</div>

<script src="https://cdn.jsdelivr.net/npm/chart.js"></script>
<script src="/script.js"></script>
</body>
</html>
)HTML";

/* ========== JAVASCRIPT ========== */
const char script_js[] PROGMEM = R"JS(
document.addEventListener("DOMContentLoaded", function () {

  function formatTime(sec) {
    var h = Math.floor(sec / 3600);
    var m = Math.floor((sec % 3600) / 60);
    var s = sec % 60;
    return String(h).padStart(2,'0') + ":" +
           String(m).padStart(2,'0') + ":" +
           String(s).padStart(2,'0');
  }

  var latestStats = {
    awake: 0,
    light: 0,
    deep: 0,
    total: 0
  };

  var ctx = document.getElementById('pieChart').getContext('2d');

  var chart = new Chart(ctx, {
    type: 'pie',
    data: {
      labels: ['Awake', 'Light Sleep', 'Deep Sleep'],
      datasets: [{
        data: [1,1,1],
        backgroundColor: ['#ff4d4d', '#ffd11a', '#3399ff']
      }]
    }
  });

  function updateAll() {
    fetch('/data').then(r => r.json()).then(d => {
      chart.data.datasets[0].data = [d.awake, d.light, d.deep];
      chart.update();
    });

    fetch('/stats').then(r => r.json()).then(s => {
      latestStats = s;

      document.getElementById('awake').innerText = formatTime(s.awake);
      document.getElementById('light').innerText = formatTime(s.light);
      document.getElementById('deep').innerText  = formatTime(s.deep);
      document.getElementById('sleep').innerText = formatTime(s.light + s.deep);
      document.getElementById('total').innerText = formatTime(s.total);
    });
  }

  window.resetData = function () {
    fetch('/reset').then(() => updateAll());
  };

  /* ===== CSV DOWNLOAD (USER-TRIGGERED, SAFE) ===== */
  window.saveData = function () {
    var date = document.getElementById('datePicker').value;
    if (!date) {
      alert("Please select a date");
      return;
    }

    var csv =
      "date,total_time,total_sleep_time,light_sleep,deep_sleep,awake\n" +
      date + "," +
      formatTime(latestStats.total) + "," +
      formatTime(latestStats.light + latestStats.deep) + "," +
      formatTime(latestStats.light) + "," +
      formatTime(latestStats.deep) + "," +
      formatTime(latestStats.awake) + "\n";

    var blob = new Blob([csv], { type: "text/csv;charset=utf-8;" });
    var url = URL.createObjectURL(blob);

    var a = document.createElement("a");
    a.href = url;
    a.download = "sleep_data_" + date + ".csv";
    document.body.appendChild(a);
    a.click();

    document.body.removeChild(a);
    URL.revokeObjectURL(url);
  };

  updateAll();
  setInterval(updateAll, 5000);
});
)JS";
/* ========== SETUP ========== */
void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);

  mpu.initialize();
  if (!mpu.testConnection()) {
    Serial.println("MPU6050 failed");
    while (1);
  }

  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) delay(500);

  server.on("/", HTTP_GET, [](AsyncWebServerRequest *r){
    r->send_P(200, "text/html", index_html);
  });

  server.on("/script.js", HTTP_GET, [](AsyncWebServerRequest *r){
    r->send_P(200, "application/javascript", script_js);
  });

  server.on("/data", HTTP_GET, [](AsyncWebServerRequest *r){
    String j = "{\"awake\":"+String(awakeEpochs)+",\"light\":"+String(lightEpochs)+",\"deep\":"+String(deepEpochs)+"}";
    r->send(200, "application/json", j);
  });

  server.on("/stats", HTTP_GET, [](AsyncWebServerRequest *r){
    String j = "{\"awake\":"+String(awakeSeconds)+",\"light\":"+String(lightSeconds)+",\"deep\":"+String(deepSeconds)+",\"total\":"+String(awakeSeconds+lightSeconds+deepSeconds)+"}";
    r->send(200, "application/json", j);
  });

  server.on("/reset", HTTP_GET, [](AsyncWebServerRequest *r){
    awakeEpochs = lightEpochs = deepEpochs = 0;
    awakeSeconds = lightSeconds = deepSeconds = 0;
    noActivityEpochs = 0;
    r->send(200, "text/plain", "RESET_OK");
  });

  server.on("/save", HTTP_GET, [](AsyncWebServerRequest *r){
    if (!r->hasParam("date")) {
      r->send(400, "text/plain", "DATE_MISSING");
      return;
    }
    String date = r->getParam("date")->value();

    Serial.println("📅 Saved Data");
    Serial.println("Date: " + date);
    Serial.println("Awake: " + String(awakeSeconds));
    Serial.println("Light: " + String(lightSeconds));
    Serial.println("Deep : " + String(deepSeconds));

    r->send(200, "text/plain", "DATA SAVED FOR " + date);
  });

  server.begin();
}

/* ========== LOOP ========== */
void loop() {
  if (millis() - lastSampleTime >= (1000 / SAMPLE_RATE_HZ)) {
    lastSampleTime = millis();

    int16_t ax, ay, az;
    mpu.getAcceleration(&ax, &ay, &az);
    accMag[sampleIndex++] = magnitude(ax/16384.0, ay/16384.0, az/16384.0);

    if (sampleIndex >= SAMPLES_PER_EPOCH) {
      float activity = variance(accMag, SAMPLES_PER_EPOCH);

      if (activity > ACTIVITY_HEAVY_TH) {
        noActivityEpochs = 0;
        awakeEpochs++;
        awakeSeconds += EPOCH_SECONDS;
      }
      else if (activity < ACTIVITY_LIGHT_TH) {
        noActivityEpochs++;
        if (noActivityEpochs >= 5) {
          deepEpochs++;
          deepSeconds += EPOCH_SECONDS;
        } else {
          lightEpochs++;
          lightSeconds += EPOCH_SECONDS;
        }
      }
      else {
        noActivityEpochs = 0;
        lightEpochs++;
        lightSeconds += EPOCH_SECONDS;
      }

      sampleIndex = 0;
    }
  }
}
