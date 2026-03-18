#include <WiFi.h>
#include <Wire.h>
#include "MPU6050.h"
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include "SPIFFS.h"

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

/* ========== CSV STORAGE (ADDED) ========== */
const char* CSV_PATH = "/sleep_data.csv";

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

int countCSVLines(const char* path) {
  if (!SPIFFS.exists(path)) return 0;

  File file = SPIFFS.open(path, FILE_READ);
  if (!file) return 0;

  int lines = 0;
  while (file.available()) {
    if (file.read() == '\n') lines++;
  }
  file.close();

  // subtract header line if present
  return (lines > 0) ? lines - 1 : 0;
}

/* ========== HTML (UI UPDATED ONLY) ========== */
const char index_html[] PROGMEM = R"HTML(
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<title>Smart Face Mask Dashboard</title>

<style>
  body {
    margin: 0;
    font-family: Arial, sans-serif;
    background: #000;
    color: #39ff14;
  }

  h1 {
    text-align: center;
    margin: 20px 0 10px;
    text-shadow: 0 0 10px #39ff14;
  }

  .divider-horizontal {
    width: 90%;
    height: 2px;
    background: #39ff14;
    margin: 0 auto 20px;
    box-shadow: 0 0 10px #39ff14;
  }

  .main {
    display: flex;
    height: calc(100vh - 100px);
  }

  .left, .right {
    width: 50%;
    padding: 30px;
  }

  .divider-vertical {
    width: 2px;
    background: #39ff14;
    box-shadow: 0 0 10px #39ff14;
  }

  /* ===== STATS HEADING ===== */
  .stats-title {
    text-align: center;
    font-size: 22px;
    font-weight: bold;
    margin-bottom: 20px;
    letter-spacing: 2px;
    text-shadow: 0 0 12px #39ff14;
  }

  .stats p {
    font-size: 18px;
    margin: 10px 0;
    text-shadow: 0 0 5px #39ff14;
    text-align: center;
  }

  .controls {
    margin-top: 30px;
    width: 100%;
  }

  /* ================= DATE PICKER ================= */
  input[type="date"] {
    width: 100%;
    padding: 12px 40px;
    background: #000;
    border: 2px solid #39ff14;
    color: #39ff14;
    font-size: 16px;
    cursor: pointer;
    box-sizing: border-box;
    box-shadow: 0 0 10px #39ff14;
    margin-bottom: 30px;
    text-align: center;

    -webkit-appearance: none;
    appearance: none;
  }

  input[type="date"]::-webkit-datetime-edit {
    display: flex;
    justify-content: center;
    align-items: center;
    text-align: center;
  }

  input[type="date"]::-webkit-datetime-edit-fields-wrapper {
    display: flex;
    justify-content: center;
    align-items: center;
  }

  input[type="date"]::-webkit-datetime-edit-day-field,
  input[type="date"]::-webkit-datetime-edit-month-field,
  input[type="date"]::-webkit-datetime-edit-year-field {
    text-align: center;
  }

  input[type="date"]::-webkit-datetime-edit-text {
    padding: 0 3px;
    text-align: center;
  }

  /* ================= BUTTONS ================= */
  button {
    width: 100%;
    padding: 14px;
    margin-bottom: 25px;
    background: transparent;
    border: 2px solid #39ff14;
    color: #39ff14;
    font-size: 16px;
    cursor: pointer;
    box-sizing: border-box;
    box-shadow: 0 0 10px #39ff14;
    transition: 0.2s;
  }

  button:hover {
    background: #39ff14;
    color: #000;
    box-shadow: 0 0 20px #39ff14;
  }

  canvas {
    max-width: 760px;
    max-height: 760px;
    margin: auto;
    display: block;
    filter: none;
  }
</style>
</head>

<body>

<h1>Smart Face Mask Dashboard</h1>
<div class="divider-horizontal"></div>

<div class="main">

  <!-- LEFT SIDE -->
  <div class="left">

    <!-- STATS HEADING -->
    <div class="stats-title">STATS</div>

    <div class="stats">
      <p>Total Time: <span id="total">00:00:00</span></p>
      <p>Total Sleep: <span id="sleep">00:00:00</span></p>
      <p>Light Sleep: <span id="light">00:00:00</span></p>
      <p>Deep Sleep: <span id="deep">00:00:00</span></p>
      <p>Active: <span id="awake">00:00:00</span></p>
    </div>

    <div class="controls">
      <input type="date" id="datePicker">
      <button onclick="saveData()">SAVE DATA</button>
      <button onclick="resetData()">RESET</button>
    </div>
  </div>

  <!-- VERTICAL DIVIDER -->
  <div class="divider-vertical"></div>

  <!-- RIGHT SIDE -->
  <div class="right">
    <canvas id="pieChart" width="650" height="650"></canvas>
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
    },
    options: {
      responsive: false,
      maintainAspectRatio: false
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

    fetch('/save?date=' + date)
      .then(() => {
        window.location.href = '/download';
      });
  };

  /* ===== FIX DATE PICKER MOUSE CLICK ISSUE ===== */
  var dateInput = document.getElementById('datePicker');

  if (dateInput && dateInput.showPicker) {
    dateInput.addEventListener("click", function () {
      this.showPicker();
    });

    dateInput.addEventListener("focus", function () {
      this.showPicker();
    });
  }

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
  
  /* ===== CSV DOWNLOAD ENDPOINT (ADDED) ===== */
  server.on("/download", HTTP_GET, [](AsyncWebServerRequest *r){
    if (!SPIFFS.exists(CSV_PATH)) {
      r->send(404, "text/plain", "NO_FILE");
      return;
    }
    r->send(SPIFFS, CSV_PATH, "text/csv", true);
  });
  
  server.on("/save", HTTP_GET, [](AsyncWebServerRequest *r){

    if (!r->hasParam("date")) {
      r->send(400, "text/plain", "DATE_MISSING");
      return;
    }

    String date = r->getParam("date")->value();

    // ===== COUNT EXISTING ENTRIES =====
    int rows = countCSVLines(CSV_PATH);

    // ===== RESET FILE AFTER 30 ENTRIES =====
    if (rows >= 30) {
      SPIFFS.remove(CSV_PATH);
    }

    bool exists = SPIFFS.exists(CSV_PATH);
    File file = SPIFFS.open(CSV_PATH, FILE_APPEND);

    if (file) {
      if (!exists) {
        file.println("date,total_time,total_sleep_time,light_sleep,deep_sleep,awake");
      }

      auto fmt = [](unsigned long s) {
        char buf[9];
        sprintf(buf, "%02lu:%02lu:%02lu", s/3600, (s%3600)/60, s%60);
        return String(buf);
      };

      file.print(date); file.print(",");
      file.print(fmt(awakeSeconds + lightSeconds + deepSeconds)); file.print(",");
      file.print(fmt(lightSeconds + deepSeconds)); file.print(",");
      file.print(fmt(lightSeconds)); file.print(",");
      file.print(fmt(deepSeconds)); file.print(",");
      file.println(fmt(awakeSeconds));

      file.close();
    }

    Serial.println("📅 Saved Data (Row " + String(rows + 1) + ")");
    r->send(200, "text/plain", "DATA SAVED");
  });
  
  /* ===== SPIFFS INIT (ADDED) ===== */
  if (!SPIFFS.begin(true)) {
    Serial.println("SPIFFS Mount Failed");
  }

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