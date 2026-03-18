#include <WiFi.h>
#include <Wire.h>
#include <MPU6050.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <SPIFFS.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include "MAX30100_PulseOximeter.h"

/* ========== ESP32 HOTSPOT CONFIG ========== */
const char* ap_ssid = "SmartFaceMask";
const char* ap_password = "12345678";   // min 8 chars (can be empty for open AP)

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

#define MIC_PIN 2

int micBaseline = 0;


/* ========== DS18B20 CONFIG ========== */
#define ONE_WIRE_BUS 3        // GPIO connected to DATA pin
#define READ_INTERVAL 30000   // 30 seconds in milliseconds

OneWire oneWire(ONE_WIRE_BUS);
DallasTemperature sensors(&oneWire);

/* ========== CONFIG ========== */
#define MIC_THRESHOLD 120
#define SAMPLE_DELAY 50            // ms (20 Hz)
#define WINDOW_SIZE 8             // 0.5 sec
#define MIN_ACTIVE_IN_WINDOW 2

#define SILENCE_WINDOWS_REQUIRED 1 // 3 × 0.5s = 1.5s silence

/* ========== PPG CONFIG ========== */
#define REPORTING_PERIOD_MS 1000
#define AVERAGE_DURATION_MS 30000
PulseOximeter pox;

uint32_t tsLastReport = 0;
uint32_t avgStartTime = 0;

float hrSum = 0;
float spo2Sum = 0;
float latestHR = -1;
float latestSpO2 = -1;
int validSamples = 0;

/* ========== HR & SPO2 MIN/MAX TRACKING (ADDED) ========== */
float minHR = 1000.0;
float maxHR = -1000.0;

float minSpO2 = 1000.0;
float maxSpO2 = -1000.0;

bool averagingStarted = false;
int consecutiveValidCount = 0;

/* ========== VARIABLES ========== */
int windowCount = 0;
int activeCount = 0;

bool snoreOngoing = false;
int silenceWindows = 0;

int snoresInEpoch = 0;
bool snoring = false;

unsigned long epochStartTime = 0;

float latestTemperatureC = -127.0;   // invalid default
float minTemperatureC = 1000.0;   // very high init
float maxTemperatureC = -1000.0;  // very low init


/* ========== TIMING ========== */
unsigned long lastReadTime = 0;

/* ========== COUNTERS (EPOCHS) ========== */
int awakeEpochs = 0;
int lightEpochs = 0;
int deepEpochs  = 0;

/* ========== TIME TRACKING (SECONDS) ========== */
unsigned long awakeSeconds = 0;
unsigned long lightSeconds = 0; 
unsigned long deepSeconds = 0;
unsigned long lightNoSnoreSeconds = 0;
unsigned long lightSnoreSeconds   = 0;
unsigned long deepNoSnoreSeconds  = 0;
unsigned long deepSnoreSeconds    = 0;
unsigned long snoringSeconds = 0;

TaskHandle_t ppgTaskHandle = NULL;

void ppgTask(void *parameter) {
  for (;;) {
    pox.update();                 // 🔥 FAST, uninterrupted
    vTaskDelay(1);                // 1 RTOS tick (~1 ms)
  }
}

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

void onBeatDetected() {
  Serial.println("Beat!!!");
}

void ppgFunction(){
  if (millis() - tsLastReport >= REPORTING_PERIOD_MS) {

    float heartRate = pox.getHeartRate();
    float spo2 = pox.getSpO2();
    if (heartRate > 0) latestHR = heartRate;
    if (spo2 > 0) latestSpO2 = spo2;


    Serial.print("HR: ");
    Serial.print(heartRate);
    Serial.print(" | SpO2: ");
    Serial.println(spo2);

    if (heartRate > 0 && spo2 > 0) {
      // ----- TRACK MIN / MAX HR -----
      if (heartRate < minHR) minHR = heartRate;
      if (heartRate > maxHR) maxHR = heartRate;

      // ----- TRACK MIN / MAX SPO2 -----
      if (spo2 < minSpO2) minSpO2 = spo2;
      if (spo2 > maxSpO2) maxSpO2 = spo2;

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

void otherFunction(){
  
  if (millis() - lastSampleTime >= (1000 / SAMPLE_RATE_HZ)) {
    lastSampleTime = millis();

    int16_t ax, ay, az;
    mpu.getAcceleration(&ax, &ay, &az);
    accMag[sampleIndex++] = magnitude(ax/16384.0, ay/16384.0, az/16384.0);

    if (sampleIndex >= SAMPLES_PER_EPOCH) {
      float activity = variance(accMag, SAMPLES_PER_EPOCH);

      bool isDeep = false;
      bool isLight = false;

      /* ===== CLASSIFY SLEEP STAGE ===== */
      if (activity > ACTIVITY_HEAVY_TH) {
        noActivityEpochs = 0;
        awakeEpochs++;
        awakeSeconds += EPOCH_SECONDS;
      }
      else if (activity < ACTIVITY_LIGHT_TH) {
        noActivityEpochs++;
        if (noActivityEpochs >= 5) {
          isDeep = true;
          deepEpochs++;
          deepSeconds += EPOCH_SECONDS;
        } else {
          isLight = true;
          lightEpochs++;
          lightSeconds += EPOCH_SECONDS;
        }
      }
      else {
        noActivityEpochs = 0;
        isLight = true;
        lightEpochs++;
        lightSeconds += EPOCH_SECONDS;
      }

      /* ===== SPLIT BY SNORING ===== */
      if (isLight) {
        if (snoring) lightSnoreSeconds += EPOCH_SECONDS;
        else         lightNoSnoreSeconds += EPOCH_SECONDS;
      }

      if (isDeep) {
        if (snoring) deepSnoreSeconds += EPOCH_SECONDS;
        else         deepNoSnoreSeconds += EPOCH_SECONDS;
      }

      /* ===== TOTAL SNORING TIME ===== */
      if (isLight && snoring) snoringSeconds += EPOCH_SECONDS;
      if (isDeep  && snoring) snoringSeconds += EPOCH_SECONDS;

      sampleIndex = 0;
    }
  }
  
  // ---------- Non-blocking microphone sampling ----------
  static unsigned long lastMicSample = 0;

  if (millis() - lastMicSample >= SAMPLE_DELAY) {
    lastMicSample = millis();

    int micValue = analogRead(MIC_PIN);
    static unsigned long lastPrint = 0;
    if (millis() - lastPrint > 500) {
      Serial.println(micValue);
      lastPrint = millis();
    }
    int deviation = abs(micValue - micBaseline);

    if (deviation > MIC_THRESHOLD) {
      activeCount++;
    }
    windowCount++;
  }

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

    // Reset epoch
    snoresInEpoch = 0;
    epochStartTime = millis();
  }

  unsigned long currentMillis = millis();

  if (currentMillis - lastReadTime >= READ_INTERVAL) {
    lastReadTime = currentMillis;

    sensors.requestTemperatures();               // Request temperature
    
    latestTemperatureC = sensors.getTempCByIndex(0);

    if (latestTemperatureC != DEVICE_DISCONNECTED_C &&
        latestTemperatureC > -100) {

      if (latestTemperatureC < minTemperatureC) {
        minTemperatureC = latestTemperatureC;
      }

      if (latestTemperatureC > maxTemperatureC) {
        maxTemperatureC = latestTemperatureC;
      }
    }

    if (latestTemperatureC == DEVICE_DISCONNECTED_C) {
      Serial.println("❌ DS18B20 not detected!");
    } else {
      Serial.print("🌡 Temperature: ");
      Serial.print(latestTemperatureC);
      Serial.println(" °C");
    }
  }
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
    display: grid;
    grid-template-columns: 0.9fr 1.55fr 1.55fr;
    grid-template-rows: auto auto;
    column-gap: 18px;
    row-gap: 14px;
    padding: 20px;
  }


  .left,{
    padding: 30px;
  }

  .divider-vertical {
    width: 2px;
    background: #39ff14;
    box-shadow: 0 0 10px #39ff14;
  }

  .left {
    grid-row: 1 / span 2;
    grid-column: 1;
  }


  .panel {
    border: 2px solid #39ff14;
    box-shadow: 0 0 15px #39ff14;
    padding: 20px;
    background: rgba(0,0,0,0.6);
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
  .panel canvas {
    height: 380px !important;
    width: 100% !important;
  }
  #pieChart {
    width: 360px !important;
    height: 360px !important;
    margin: auto;
  }
  #pieChart {
    display: block;
  }
</style>
</head>

<body>

<h1>Smart Face Mask Dashboard</h1>
<div class="divider-horizontal"></div>

<div class="main">

  <!-- LEFT SIDE -->
  <div class="left panel">

    <!-- STATS HEADING -->
    <div class="stats-title">STATS</div>

    <div class="stats">
      <p>Total Time: <span id="total">00:00:00</span></p>
      <p>Total Sleep: <span id="sleep">00:00:00</span></p>
      <p>Light Sleep: <span id="light">00:00:00</span></p>
      <p>Deep Sleep: <span id="deep">00:00:00</span></p>
      <p>Snoring Time: <span id="snoring">00:00:00</span></p>
      <p>Active: <span id="awake">00:00:00</span></p>
      <p>Temperature: <span id="temperature">--.- °C</span></p>
      <p>Heart Rate: <span id="hrStat">-- BPM</span></p>
      <p>SpO₂: <span id="spo2Stat">-- %</span></p>
    </div>

    <div class="controls">
      <input type="date" id="datePicker">
      <button onclick="saveData()">SAVE DATA</button>
      <button onclick="resetData()">RESET</button>
    </div>
  </div>


  <!-- RIGHT SIDE -->
  <!-- TEMPERATURE -->
  <div class="panel">
    <h3 style="text-align:center;">Temperature (°C)</h3>
    <canvas id="tempChart"></canvas>
  </div>

  <!-- PIE CHART -->
  <div class="panel">
    <canvas id="pieChart"></canvas>
  </div>

  <!-- HEART RATE -->
  <div class="panel">
    <h3 style="text-align:center; color:#ff4d4d;">Heart Rate (BPM)</h3>
    <canvas id="hrChart"></canvas>
  </div>

  <!-- SPO2 -->
  <div class="panel">
    <h3 style="text-align:center; color:#00ffff;">SpO₂ (%)</h3>
    <canvas id="spo2Chart"></canvas>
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
  var tempData = [];
  var timeLabels = [];
  var startTime = Date.now();
  var MAX_POINTS = 30;        // last 30 epochs (15 min if 30s epoch)
  var lastTempUpdate = 0;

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
      labels: [
        'Awake',
        'Light Sleep (No Snoring)',
        'Light Sleep (With Snoring)',
        'Deep Sleep (No Snoring)',
        'Deep Sleep (With Snoring)'
      ],
      datasets: [{
        data: [1, 1, 1, 1, 1],
        backgroundColor: [
          '#ff4d4d',   // Awake (same)
          '#ffd11a',   // Light no snore (same yellow)
          '#ffd11a',   // Light snore (same yellow)
          '#3399ff',   // Deep no snore (same blue)
          '#3399ff'    // Deep snore (same blue)
        ]
      }]
    },
    options: {
      responsive: false,
      maintainAspectRatio: false,
      plugins: {
        legend: {
          labels: {
            generateLabels: function(chart) {
              return [
                {
                  text: 'Awake',
                  fillStyle: '#ff4d4d',
                  strokeStyle: '#ff4d4d',
                  lineWidth: 1,
                  fontColor: '#39ff14',   // 🟢 REQUIRED
                  color: '#39ff14',       // 🟢 REQUIRED
                  indexGroup: [0]
                },
                {
                  text: 'Light Sleep (Snore and No Snore)',
                  fillStyle: '#ffd11a',
                  strokeStyle: '#ffd11a',
                  lineWidth: 1,
                  fontColor: '#39ff14',
                  color: '#39ff14',
                  indexGroup: [1, 2]
                },
                {
                  text: 'Deep Sleep (Snore and No Snore)',
                  fillStyle: '#3399ff',
                  strokeStyle: '#3399ff',
                  lineWidth: 1,
                  fontColor: '#39ff14',
                  color: '#39ff14',
                  indexGroup: [3, 4]
                }
              ];
            }
          },
          onClick: function(e, legendItem, legend) {
            const chart = legend.chart;
            const meta = chart.getDatasetMeta(0);
            const indices = legendItem.indexGroup;

            const hidden = meta.data[indices[0]].hidden;

            indices.forEach(i => {
              meta.data[i].hidden = !hidden;
            });

            chart.update();
          }
        }
      }
    }
  });

  var tctx = document.getElementById('tempChart').getContext('2d');

  const neonGlowPlugin = {
    id: 'neonGlow',
    beforeDatasetDraw(chart, args) {
      const ctx = chart.ctx;
      ctx.save();
      ctx.shadowColor = '#39ff14';   // parrot green
      ctx.shadowBlur = 20;           // glow strength
      ctx.shadowOffsetX = 0;
      ctx.shadowOffsetY = 0;
    },
    afterDatasetDraw(chart, args) {
      chart.ctx.restore();
    }
  };

  var tempChart = new Chart(tctx, {
    type: 'line',
    data: {
      labels: [],        // timestamps go here
      datasets: [{
        label: 'Temperature (°C)',
        data: [],
        borderColor: '#39ff14',
        backgroundColor: 'rgba(57,255,20,0.08)',
        borderWidth: 3,
        tension: 0.35,
        fill: true,
        pointRadius: 4,
        pointHoverRadius: 7,
        pointBackgroundColor: '#39ff14',
        pointBorderColor: '#39ff14'
      }]
    },
    options: {
      responsive: false,
      maintainAspectRatio: false,
      animation: false,          // smoother real-time update
      scales: {
        x: {
          ticks: {
            color: '#39ff14',
            maxRotation: 0,
            autoSkip: true,
            maxTicksLimit: 8
          },
          grid: {
            color: '#222'
          }
        },
        y: {
          min: 10,
          max: 35,
          ticks: {
            stepSize: 5,
            color: '#39ff14',
            callback: function(value) {
              return value + "°C";
            }
          },
          grid: {
            color: '#222'
          }
        }
      },
      plugins: {
        legend: {
          labels: {
            color: '#39ff14'
          }
        }
      }
    },
    plugins: [neonGlowPlugin]
  });

  // ===== HEART RATE CHART (ADDED) =====
  var hrCtx = document.getElementById('hrChart').getContext('2d');

  var hrChart = new Chart(hrCtx, {
    type: 'line',
    data: {
      labels: [],
      datasets: [{
        label: 'Heart Rate (BPM)',
        data: [],
        borderColor: '#ff4d4d',
        backgroundColor: 'rgba(255,77,77,0.08)',
        borderWidth: 3,
        tension: 0.35,
        fill: true,
        pointRadius: 4,
        pointBackgroundColor: '#ff4d4d'
      }]
    },
    options: {
      responsive: false,
      maintainAspectRatio: false,
      animation: false,
      scales: {
        x: { ticks: { color: '#39ff14' }, grid: { color: '#222' }},
        y: {
          min: 50,
          max: 100,
          ticks: {
            color: '#39ff14',
            stepSize: 5,
            callback: function(value) {
              return value + " BPM";
            }
          },
          grid: { color: '#222' }
        }
      },
      plugins: {
        legend: { labels: { color: '#39ff14' } }
      }
    },
    plugins: [neonGlowPlugin]
  });

  // ===== SPO2 CHART (ADDED) =====
  var spo2Ctx = document.getElementById('spo2Chart').getContext('2d');

  var spo2Chart = new Chart(spo2Ctx, {
    type: 'line',
    data: {
      labels: [],
      datasets: [{
        label: 'SpO₂ (%)',
        data: [],
        borderColor: '#00ffff',
        backgroundColor: 'rgba(0,255,255,0.08)',
        borderWidth: 3,
        tension: 0.35,
        fill: true,
        pointRadius: 4,
        pointBackgroundColor: '#00ffff'
      }]
    },
    options: {
      responsive: false,
      maintainAspectRatio: false,
      animation: false,
      scales: {
        x: { ticks: { color: '#39ff14' }, grid: { color: '#222' }},
        y: { min: 85, max: 100, ticks: { color: '#39ff14' }, grid: { color: '#222' }}
      },
      plugins: {
        legend: { labels: { color: '#39ff14' } }
      }
    },
    plugins: [neonGlowPlugin]
  });

  function updateAll() {

    // ---------- PIE CHART ----------
    fetch('/data')
      .then(r => r.json())
      .then(d => {
        chart.data.datasets[0].data = [
          d.awake,
          d.light_no_snore,
          d.light_snore,
          d.deep_no_snore,
          d.deep_snore
        ];
        chart.update();
      });

    // ---------- STATS + TEMPERATURE GRAPH ----------
    fetch('/stats')
      .then(r => r.json())
      .then(s => {
        const now = new Date();
        const label =
          String(now.getHours()).padStart(2, '0') + ":" +
          String(now.getMinutes()).padStart(2, '0') + ":" +
          String(now.getSeconds()).padStart(2, '0');


        // ----- TEXT STATS -----
        document.getElementById('awake').innerText   = formatTime(s.awake);
        document.getElementById('light').innerText   = formatTime(s.light);
        document.getElementById('deep').innerText    = formatTime(s.deep);
        document.getElementById('sleep').innerText   = formatTime(s.light + s.deep);
        document.getElementById('snoring').innerText = formatTime(s.snoring);
        document.getElementById('total').innerText   = formatTime(s.total);
        document.getElementById('temperature').innerText =
          (s.temperature > -100)
            ? s.temperature.toFixed(1) + " °C"
            : "--.- °C";

        // ----- TEMPERATURE GRAPH (ONCE PER EPOCH) -----
        if (
          s.temperature > -100 &&
          (Date.now() - lastTempUpdate) >= 30000
        ) {
          lastTempUpdate = Date.now();

          tempChart.data.labels.push(label);
          tempChart.data.datasets[0].data.push(s.temperature);

          if (tempChart.data.labels.length > MAX_POINTS) {
            tempChart.data.labels.shift();
            tempChart.data.datasets[0].data.shift();
          }

          tempChart.update();
        }
        // ----- HR & SPO2 STATS -----
        document.getElementById('hrStat').innerText =
          (s.hr > 0) ? s.hr.toFixed(1) + " BPM" : "-- BPM";

        document.getElementById('spo2Stat').innerText =
          (s.spo2 > 0) ? s.spo2.toFixed(1) + " %" : "-- %";


        // ===== HEART RATE GRAPH UPDATE (ADDED) =====
        if (s.hr > 0) {
          hrChart.data.labels.push(label);
          hrChart.data.datasets[0].data.push(s.hr);

          if (hrChart.data.labels.length > MAX_POINTS) {
            hrChart.data.labels.shift();
            hrChart.data.datasets[0].data.shift();
          }
          hrChart.update();
        }

        // ===== SPO2 GRAPH UPDATE (ADDED) =====
        if (s.spo2 > 0) {
          spo2Chart.data.labels.push(label);
          spo2Chart.data.datasets[0].data.push(s.spo2);

          if (spo2Chart.data.labels.length > MAX_POINTS) {
            spo2Chart.data.labels.shift();
            spo2Chart.data.datasets[0].data.shift();
          }
          spo2Chart.update();
        }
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
  Wire.begin(6, 7); 
  Wire.setClock(100000);   // ⭐ VERY IMPORTANT for MAX30100

  delay(2000);

  Serial.println("I2C scan start");
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.print("Found device at 0x");
      Serial.println(addr, HEX);
    }
  }


  if (!pox.begin()) {
    Serial.println("FAILED");
    for (;;);
  } else {
    Serial.println("SUCCESS");
  }

  pox.setIRLedCurrent(MAX30100_LED_CURR_7_6MA);
  pox.setOnBeatDetectedCallback(onBeatDetected);

  xTaskCreate(
    ppgTask,              // Task function
    "PPG_Task",           // Name
    4096,                 // Stack size
    NULL,                 // Parameter
    2,                    // Priority (higher than loop)
    &ppgTaskHandle       // Task handle                     // 🔥 Core 0
  );
  
  mpu.initialize();
  if (!mpu.testConnection()) {
    Serial.println("MPU6050 failed");
    while (1);
  }

  /* ===== SPIFFS INIT (ADDED) ===== */
  if (!SPIFFS.begin(true)) {
    Serial.println("SPIFFS Mount Failed");
  }

  /* ========== START ESP32 HOTSPOT ========== */
  WiFi.mode(WIFI_AP);
  WiFi.softAP(ap_ssid, ap_password);

  IPAddress IP = WiFi.softAPIP();
  Serial.println("📡 ESP32 Hotspot Started");
  Serial.print("📶 SSID: ");
  Serial.println(ap_ssid);
  Serial.print("🌐 Access Dashboard at: http://");
  Serial.println(IP);


  sensors.begin();
  Serial.println("DS18B20 Temperature Sensor Started");

  server.on("/", HTTP_GET, [](AsyncWebServerRequest *r){
    r->send_P(200, "text/html", index_html);
  });

  server.on("/script.js", HTTP_GET, [](AsyncWebServerRequest *r){
    r->send_P(200, "application/javascript", script_js);
  });

  server.on("/data", HTTP_GET, [](AsyncWebServerRequest *r){
    String j = "{";
    j += "\"awake\":" + String(awakeSeconds) + ",";
    j += "\"light_no_snore\":" + String(lightNoSnoreSeconds) + ",";
    j += "\"light_snore\":" + String(lightSnoreSeconds) + ",";
    j += "\"deep_no_snore\":" + String(deepNoSnoreSeconds) + ",";
    j += "\"deep_snore\":" + String(deepSnoreSeconds);
    j += "}";

    r->send(200, "application/json", j);
  });


  server.on("/stats", HTTP_GET, [](AsyncWebServerRequest *r){
    unsigned long snoringTime =
        lightSnoreSeconds + deepSnoreSeconds;

    String j = "{";
    j += "\"awake\":"   + String(awakeSeconds) + ",";
    j += "\"light\":"   + String(lightSeconds) + ",";
    j += "\"deep\":"    + String(deepSeconds) + ",";
    j += "\"snoring\":" + String(snoringTime) + ",";
    j += "\"temperature\":" + String(latestTemperatureC, 1) + ",";
    j += "\"hr\":" + String(latestHR, 1) + ",";
    j += "\"spo2\":" + String(latestSpO2, 1) + ",";
    j += "\"total\":"   + String(awakeSeconds + lightSeconds + deepSeconds);
    j += "}";

    r->send(200, "application/json", j);
  });

  server.on("/reset", HTTP_GET, [](AsyncWebServerRequest *r){
    awakeEpochs = lightEpochs = deepEpochs = 0;
    awakeSeconds = lightSeconds = deepSeconds = 0;

    lightNoSnoreSeconds = 0;
    lightSnoreSeconds   = 0;
    deepNoSnoreSeconds  = 0;
    deepSnoreSeconds    = 0;
    lightSnoreSeconds = 0;
    deepSnoreSeconds  = 0;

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
        file.println(
          "date,"
          "total_time,"
          "total_sleep_time,"
          "light_sleep,"
          "deep_sleep,"
          "awake,"
          "snoring_time,"
          "min_temperature,"
          "max_temperature,"
          "min_heart_rate,"
          "max_heart_rate,"
          "min_spo2,"
          "max_spo2"
        );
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
      file.print(fmt(awakeSeconds)); file.print(",");
      // Snoring time
      file.print(fmt(snoringSeconds));                           file.print(",");

      // Min / Max temperature
      // Min / Max temperature
      file.print(minTemperatureC, 1); file.print(",");
      file.print(maxTemperatureC, 1); file.print(",");

      // Min / Max heart rate
      if (minHR < 1000 && maxHR > 0) {
        file.print(minHR, 1);
      } else {
        file.print("NA");
      }
      file.print(",");

      if (maxHR > 0) {
        file.print(maxHR, 1);
      } else {
        file.print("NA");
      }
      file.print(",");

      // Min / Max SpO2
      if (minSpO2 < 1000 && maxSpO2 > 0) {
        file.print(minSpO2, 1);
      } else {
        file.print("NA");
      }
      file.print(",");

      if (maxSpO2 > 0) {
        file.println(maxSpO2, 1);
      } else {
        file.println("NA");
      }

      file.close();

      minTemperatureC = 1000.0;
      maxTemperatureC = -1000.0;
      snoringSeconds  = 0; 
      minHR   = 1000.0;
      maxHR   = -1000.0;
      minSpO2 = 1000.0;
      maxSpO2 = -1000.0;
    }

    Serial.println("📅 Saved Data (Row " + String(rows + 1) + ")");
    r->send(200, "text/plain", "DATA SAVED");
  });
  
  

  delay(1000);
  
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);

    // Calibrate mic baseline (silence)
  long sum = 0;
  for (int i = 0; i < 200; i++) {
    sum += analogRead(MIC_PIN);
    delay(2);
  }
  micBaseline = sum / 200;
  Serial.print("🎤 Mic baseline: ");
  Serial.println(micBaseline);

  epochStartTime = millis();
  Serial.println("Snore Detection with Debounce Started");

  server.begin();
}

/* ========== LOOP ========== */
void loop() {
  ppgFunction();
  otherFunction();
}