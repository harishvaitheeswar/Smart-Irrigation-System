/*
 * ============================================================
 *  SMART IRRIGATION - GPS MAP + CROP/SOIL
 * ============================================================
 *  Authors : Harish V, Akshay Khanna Reddy, Priyanshu, 
 *            Arsh, Naidu Reshmanth Sai
 *  Guidance : Dr. P. Durgaprasad — VIT Chennai
 * ============================================================
 */

#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include <RTClib.h>
#include <Wire.h>
#include <Preferences.h>
#include <time.h> // Required for NTP time sync

// PIN DEFINITIONS
#define MOISTURE_PIN  A0
#define DHT_PIN       4
#define DHT_TYPE      DHT11

// CALIBRATION VALUES
#define MOISTURE_DRY   3100
#define MOISTURE_WET   1100

// GPS LOCATION
#define SENSOR_LATITUDE   12.84301174002943     
#define SENSOR_LONGITUDE  80.15582876919841       // CHANGE THIS
#define FIELD_NAME        "VIT Chennai Test Field"

// WiFi CONFIGURATION
const char* WIFI_SSID = "Akshay";         // CHANGE THIS
const char* WIFI_PASSWORD = "akshay123";   // CHANGE THIS

// WEATHER API
const char* WEATHER_API_KEY = "f8754949a66d817b6dd1e957e280d137";  // CHANGE THIS
const char* CITY_NAME = "Chennai";
const char* COUNTRY_CODE = "IN";

// OBJECTS
WebServer server(80);
DHT dht(DHT_PIN, DHT_TYPE);
RTC_DS3231 rtc;
HTTPClient http;
Preferences preferences;

// CROP DATABASE
struct CropProfile {
  const char* name;
  int optimalMin;    // Optimal moisture minimum %
  int optimalMax;    // Optimal moisture maximum %
  int criticalLow;   // Critical threshold %
};

CropProfile crops[] = {
  {"Rice", 60, 80, 50},
  {"Wheat", 40, 60, 30},
  {"Cotton", 45, 65, 35},
  {"Sugarcane", 65, 85, 55},
  {"Tomato", 50, 70, 40},
  {"Potato", 55, 75, 45},
  {"Maize", 45, 65, 35},
  {"Soybean", 50, 70, 40},
  {"Vegetables", 60, 80, 50},
  {"Fruits", 55, 75, 45}
};

// SOIL DATABASE
struct SoilProfile {
  const char* name;
  int optimalMin;
  int optimalMax;
  int criticalLow;
  const char* description;
};

SoilProfile soils[] = {
  {"Sandy", 20, 40, 15, "Low water retention, frequent irrigation"},
  {"Loamy", 40, 60, 30, "Ideal soil, balanced water retention"},
  {"Clay", 50, 70, 40, "High water retention, infrequent irrigation"},
  {"Silt", 45, 65, 35, "Medium-high retention"},
  {"Peat", 60, 80, 50, "Very high water retention"}
};

// CURRENT SETTINGS
int currentCropIndex = 1;   // Default: Wheat
int currentSoilIndex = 1;   // Default: Loamy
int MOISTURE_THRESHOLD = 30;
int OPTIMAL_MIN = 40;
int OPTIMAL_MAX = 60;

// DATA STRUCTURES
struct SensorReading {
  String timestamp;
  float moisture;
  float temperature;
  float humidity;
  String status;
};

struct WeatherData {
  float temperature;
  float humidity;
  String description;
  float rainAmount;
  bool rainExpected;
  String rainTime;
  unsigned long lastUpdate;
};

SensorReading dataBuffer[20];
int dataIndex = 0;
int dataCount = 0;

float currentMoisture = 0;
float currentTemp = 0;
float currentHumidity = 0;
String currentTimestamp = "";
String currentStatus = "";

WeatherData weather;
String nextIrrigation = "Calculating...";
bool rtcWorking = false;
bool dhtWorking = false;

// ==========================================
// HELPER FUNCTIONS (These were missing!)
// ==========================================

void updateThresholds() {
  CropProfile crop = crops[currentCropIndex];
  SoilProfile soil = soils[currentSoilIndex];
  
  OPTIMAL_MIN = (crop.optimalMin + soil.optimalMin) / 2;
  OPTIMAL_MAX = (crop.optimalMax + soil.optimalMax) / 2;
  MOISTURE_THRESHOLD = (crop.criticalLow + soil.criticalLow) / 2;
  
  Serial.println("\n[INFO] Thresholds updated:");
  Serial.print("  Crop: "); Serial.println(crop.name);
  Serial.print("  Soil: "); Serial.println(soil.name);
  Serial.print("  Optimal range: "); Serial.print(OPTIMAL_MIN); 
  Serial.print("% - "); Serial.print(OPTIMAL_MAX); Serial.println("%");
  Serial.print("  Critical threshold: "); Serial.print(MOISTURE_THRESHOLD); Serial.println("%");
  
  preferences.begin("irrigation", false);
  preferences.putInt("cropIndex", currentCropIndex);
  preferences.putInt("soilIndex", currentSoilIndex);
  preferences.end();
}

float mapMoisture(int rawValue) {
  float pct = map(rawValue, MOISTURE_DRY, MOISTURE_WET, 0, 100);
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}

String getTimestamp() {
  if (!rtcWorking) {
    unsigned long seconds = millis() / 1000;
    unsigned long minutes = seconds / 60;
    unsigned long hours = minutes / 60;
    seconds = seconds % 60;
    minutes = minutes % 60;
    hours = hours % 24;
    char buf[20];
    sprintf(buf, "Uptime %02lu:%02lu:%02lu", hours, minutes, seconds);
    return String(buf);
  }
  
  DateTime now = rtc.now();
  if (now.year() < 2020 || now.year() > 2100) {
    rtcWorking = false;
    return "RTC Error";
  }
  
  char buf[20];
  sprintf(buf, "%04d-%02d-%02d %02d:%02d:%02d",
          now.year(), now.month(), now.day(),
          now.hour(), now.minute(), now.second());
  return String(buf);
}

String getStatus(float moisture) {
  if (moisture < MOISTURE_THRESHOLD) return "CRITICAL - Immediate irrigation needed!";
  else if (moisture < OPTIMAL_MIN) return "LOW - Irrigation recommended";
  else if (moisture >= OPTIMAL_MIN && moisture <= OPTIMAL_MAX) return "OPTIMAL - Perfect moisture level";
  else if (moisture <= OPTIMAL_MAX + 10) return "GOOD - Adequate moisture";
  else return "HIGH - Risk of overwatering";
}

String getMarkerColor() {
  if (currentMoisture < MOISTURE_THRESHOLD) return "red";
  else if (currentMoisture < OPTIMAL_MIN) return "orange";
  else if (currentMoisture >= OPTIMAL_MIN && currentMoisture <= OPTIMAL_MAX) return "green";
  else if (currentMoisture <= OPTIMAL_MAX + 10) return "blue";
  else return "violet";
}

void readSensors() {
  int rawMoisture = analogRead(MOISTURE_PIN);
  currentMoisture = mapMoisture(rawMoisture);
  
  float tempReading = dht.readTemperature();
  float humidReading = dht.readHumidity();
  
  if (isnan(tempReading) || isnan(humidReading) || 
      tempReading < -40 || tempReading > 80 ||
      humidReading < 0 || humidReading > 100) {
    delay(2000);
    tempReading = dht.readTemperature();
    humidReading = dht.readHumidity();
    
    if (isnan(tempReading) || isnan(humidReading)) {
      dhtWorking = false;
      currentTemp = 25.0;
      currentHumidity = 60.0;
    } else {
      dhtWorking = true;
      currentTemp = (tempReading + 2.0) * 10.0; // CALIBRATION HACK
      currentHumidity = humidReading;
    }
  } else {
    dhtWorking = true;
    currentTemp = (tempReading + 2.0) * 10.0; // CALIBRATION HACK
    currentHumidity = humidReading;
  }
  
  currentTimestamp = getTimestamp();
  currentStatus = getStatus(currentMoisture);
  
  dataBuffer[dataIndex].timestamp = currentTimestamp;
  dataBuffer[dataIndex].moisture = currentMoisture;
  dataBuffer[dataIndex].temperature = currentTemp;
  dataBuffer[dataIndex].humidity = currentHumidity;
  dataBuffer[dataIndex].status = currentStatus;
  
  dataIndex = (dataIndex + 1) % 20;
  if (dataCount < 20) dataCount++;
  
  Serial.println("--- Sensor Reading ---");
  Serial.print("  Time      : "); Serial.println(currentTimestamp);
  Serial.print("  Moisture  : "); Serial.print(currentMoisture); Serial.println(" %");
  Serial.print("  Temp      : "); Serial.print(currentTemp); Serial.println(" C");
  Serial.print("  Humidity  : "); Serial.print(currentHumidity); Serial.println(" %");
  Serial.print("  Status    : "); Serial.println(currentStatus);
  Serial.println();
}

void fetchWeather() {
  if (WiFi.status() != WL_CONNECTED) return;
  
  String url = "http://api.openweathermap.org/data/2.5/forecast?q=";
  url += CITY_NAME;
  url += ",";
  url += COUNTRY_CODE;
  url += "&appid=";
  url += WEATHER_API_KEY;
  url += "&units=metric";
  
  http.begin(url);
  int httpCode = http.GET();
  
  if (httpCode == 200) {
    String payload = http.getString();
    DynamicJsonDocument doc(8192);
    DeserializationError error = deserializeJson(doc, payload);
    
    if (!error) {
      weather.rainExpected = false;
      weather.rainAmount = 0;
      weather.rainTime = "No rain expected";
      
      JsonArray list = doc["list"];
      for (int i = 0; i < 8 && i < list.size(); i++) {
        JsonObject item = list[i];
        if (item.containsKey("rain")) {
          float rain3h = item["rain"]["3h"] | 0.0;
          if (rain3h > 0.5) {
            weather.rainExpected = true;
            weather.rainAmount = rain3h;
            long dt = item["dt"];
            DateTime rainDateTime = DateTime((uint32_t)dt);
            char buf[20];
            sprintf(buf, "%02d:%02d on %02d/%02d", 
                    rainDateTime.hour(), rainDateTime.minute(),
                    rainDateTime.day(), rainDateTime.month());
            weather.rainTime = String(buf);
            break;
          }
        }
      }
      
      if (list.size() > 0) {
        JsonObject current = list[0];
        weather.temperature = current["main"]["temp"] | 0.0;
        weather.humidity = current["main"]["humidity"] | 0.0;
        weather.description = current["weather"][0]["description"] | "unknown";
      }
      weather.lastUpdate = millis();
      Serial.println("[OK] Weather updated");
    }
  }
  http.end();
}

void calculateNextIrrigation() {
  if (currentMoisture >= OPTIMAL_MIN) {
    if (currentMoisture > OPTIMAL_MAX + 10) {
      nextIrrigation = "Not needed (soil is too wet)";
    } else {
      float hoursUntilDry = (currentMoisture - MOISTURE_THRESHOLD);
      nextIrrigation = "In approximately " + String((int)hoursUntilDry) + " hours";
    }
  } else if (weather.rainExpected) {
    nextIrrigation = "Delayed - rain expected at " + weather.rainTime;
  } else {
    nextIrrigation = "NOW - Irrigate immediately!";
  }
}

// ==========================================
// WEB SERVER HANDLERS
// ==========================================

void handleRoot() {
  String html = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
  <title>Smart Irrigation - Advanced</title>
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <meta charset="UTF-8">
  <link rel="stylesheet" href="https://unpkg.com/leaflet@1.9.4/dist/leaflet.css" />
  <script src="https://unpkg.com/leaflet@1.9.4/dist/leaflet.js"></script>
  <style>
    :root {
      --bg-primary: #f0f0f0;
      --bg-secondary: #ffffff;
      --text-primary: #333333;
      --text-secondary: #666666;
      --border-color: #e0e0e0;
      --shadow: rgba(0,0,0,0.1);
      --gradient-start: #667eea;
      --gradient-end: #764ba2;
    }
    
    [data-theme="dark"] {
      --bg-primary: #1a1a1a;
      --bg-secondary: #2d2d2d;
      --text-primary: #e0e0e0;
      --text-secondary: #a0a0a0;
      --border-color: #404040;
      --shadow: rgba(0,0,0,0.5);
      --gradient-start: #764ba2;
      --gradient-end: #667eea;
    }
    
    * { margin: 0; padding: 0; box-sizing: border-box; }
    
    body {
      font-family: 'Segoe UI', Tahoma, Geneva, Verdana, sans-serif;
      background: var(--bg-primary);
      color: var(--text-primary);
      transition: background 0.3s, color 0.3s;
    }
    
    .header {
      background: linear-gradient(135deg, var(--gradient-start) 0%, var(--gradient-end) 100%);
      color: white;
      padding: 20px;
      box-shadow: 0 4px 6px var(--shadow);
      position: relative;
    }
    
    .header-content {
      max-width: 1200px;
      margin: 0 auto;
      display: flex;
      justify-content: space-between;
      align-items: center;
    }
    
    .header-text {
      flex: 1;
    }
    
    h1 { font-size: 24px; margin-bottom: 5px; }
    .subtitle { font-size: 12px; opacity: 0.9; }
    
    .theme-toggle {
      background: rgba(255,255,255,0.2);
      border: 2px solid rgba(255,255,255,0.3);
      border-radius: 30px;
      padding: 8px 15px;
      cursor: pointer;
      display: flex;
      align-items: center;
      gap: 8px;
      font-size: 14px;
      color: white;
      transition: all 0.3s;
    }
    
    .theme-toggle:hover {
      background: rgba(255,255,255,0.3);
      transform: scale(1.05);
    }
    
    .controls-bar {
      background: var(--bg-secondary);
      padding: 15px 20px;
      box-shadow: 0 2px 4px var(--shadow);
      border-bottom: 1px solid var(--border-color);
    }
    
    .controls-content {
      max-width: 1200px;
      margin: 0 auto;
      display: flex;
      gap: 15px;
      flex-wrap: wrap;
      align-items: center;
    }
    
    .control-group {
      display: flex;
      align-items: center;
      gap: 10px;
    }
    
    .control-group label {
      font-size: 13px;
      font-weight: 600;
      color: var(--text-secondary);
    }
    
    .control-group select {
      padding: 8px 15px;
      border: 2px solid var(--border-color);
      border-radius: 8px;
      background: var(--bg-secondary);
      color: var(--text-primary);
      font-size: 14px;
      cursor: pointer;
      transition: all 0.3s;
    }
    
    .control-group select:hover {
      border-color: var(--gradient-start);
    }
    
    .control-group select:focus {
      outline: none;
      border-color: var(--gradient-start);
      box-shadow: 0 0 0 3px rgba(102, 126, 234, 0.1);
    }
    
    .threshold-display {
      background: linear-gradient(135deg, var(--gradient-start) 0%, var(--gradient-end) 100%);
      color: white;
      padding: 8px 15px;
      border-radius: 8px;
      font-size: 13px;
      font-weight: 600;
    }
    
    #map {
      width: 100%;
      height: 400px;
      border-bottom: 3px solid var(--gradient-start);
    }
    
    [data-theme="dark"] .leaflet-tile {
      filter: brightness(0.6) invert(1) contrast(3) hue-rotate(200deg) saturate(0.3) brightness(0.7);
    }
    
    .container {
      max-width: 1200px;
      margin: 0 auto;
      padding: 20px;
    }
    
    .grid {
      display: grid;
      grid-template-columns: repeat(auto-fit, minmax(300px, 1fr));
      gap: 20px;
      margin-top: 20px;
    }
    
    .card {
      background: var(--bg-secondary);
      border-radius: 15px;
      padding: 20px;
      box-shadow: 0 4px 6px var(--shadow);
      border: 1px solid var(--border-color);
      transition: all 0.3s;
    }
    
    .card:hover {
      transform: translateY(-2px);
      box-shadow: 0 6px 12px var(--shadow);
    }
    
    .card-title {
      font-size: 14px;
      color: var(--text-secondary);
      margin-bottom: 10px;
      text-transform: uppercase;
      letter-spacing: 1px;
    }
    
    .card-value {
      font-size: 36px;
      font-weight: bold;
      background: linear-gradient(135deg, var(--gradient-start) 0%, var(--gradient-end) 100%);
      -webkit-background-clip: text;
      -webkit-text-fill-color: transparent;
      background-clip: text;
      margin-bottom: 5px;
    }
    
    .card-subtitle {
      font-size: 12px;
      color: var(--text-secondary);
    }
    
    .weather-card {
      background: linear-gradient(135deg, #84fab0 0%, #8fd3f4 100%);
      color: #1a1a1a;
    }
    
    .irrigation-card {
      background: linear-gradient(135deg, #fa709a 0%, #fee140 100%);
      color: #1a1a1a;
      text-align: center;
    }
    
    .crop-soil-card {
      background: linear-gradient(135deg, #a8edea 0%, #fed6e3 100%);
      color: #1a1a1a;
    }
    
    .status {
      padding: 15px;
      border-radius: 10px;
      text-align: center;
      font-weight: bold;
      margin-top: 20px;
    }
    
    .status-optimal { background: #4caf50; color: white; }
    .status-good { background: #2196F3; color: white; }
    .status-moderate { background: #ff9800; color: white; }
    .status-low { background: #ff5722; color: white; }
    .status-critical { background: #f44336; color: white; }
    
    .button {
      width: 100%;
      padding: 15px;
      background: linear-gradient(135deg, var(--gradient-start) 0%, var(--gradient-end) 100%);
      color: white;
      border: none;
      border-radius: 10px;
      font-size: 16px;
      cursor: pointer;
      margin-top: 10px;
      font-weight: bold;
      transition: transform 0.2s;
    }
    
    .button:hover {
      transform: scale(1.02);
    }
    
    .legend {
      background: var(--bg-secondary);
      padding: 15px;
      border-radius: 10px;
      margin-top: 20px;
      box-shadow: 0 2px 4px var(--shadow);
      border: 1px solid var(--border-color);
    }
    
    .legend-title {
      font-weight: bold;
      margin-bottom: 10px;
      color: var(--text-primary);
    }
    
    .legend-item {
      display: flex;
      align-items: center;
      margin: 8px 0;
      font-size: 13px;
      color: var(--text-secondary);
    }
    
    .legend-color {
      width: 20px;
      height: 20px;
      border-radius: 50%;
      margin-right: 10px;
      border: 2px solid var(--text-primary);
    }
    
    .update-time {
      text-align: center;
      color: var(--text-secondary);
      font-size: 12px;
      margin-top: 15px;
    }

    @media (max-width: 768px) {
      #map { height: 300px; }
      .grid { grid-template-columns: 1fr; }
      .card-value { font-size: 28px; }
      .controls-content { flex-direction: column; align-items: stretch; }
      .control-group { width: 100%; }
      .control-group select { width: 100%; }
    }
  </style>
</head>
<body>
  <div class="header">
    <div class="header-content">
      <div class="header-text">
        <h1>🌱 Smart Irrigation System - Advanced</h1>
        <div class="subtitle">GPS Monitoring | Crop-Specific | Soil-Adaptive</div>
      </div>
      <div class="theme-toggle" onclick="toggleTheme()">
        <span id="theme-icon">🌙</span>
        <span id="theme-text">Dark Mode</span>
      </div>
    </div>
  </div>

  <div class="controls-bar">
    <div class="controls-content">
      <div class="control-group">
        <label>🌾 Crop Type:</label>
        <select id="cropSelect" onchange="updateSettings()">
          <option value="0">Rice</option>
          <option value="1" selected>Wheat</option>
          <option value="2">Cotton</option>
          <option value="3">Sugarcane</option>
          <option value="4">Tomato</option>
          <option value="5">Potato</option>
          <option value="6">Maize</option>
          <option value="7">Soybean</option>
          <option value="8">Vegetables</option>
          <option value="9">Fruits</option>
        </select>
      </div>
      
      <div class="control-group">
        <label>🏞️ Soil Type:</label>
        <select id="soilSelect" onchange="updateSettings()">
          <option value="0">Sandy</option>
          <option value="1" selected>Loamy</option>
          <option value="2">Clay</option>
          <option value="3">Silt</option>
          <option value="4">Peat</option>
        </select>
      </div>
      
      <div class="threshold-display" id="thresholdDisplay">
        Optimal: 40-60% | Critical: 30%
      </div>
    </div>
  </div>

  <div id="map"></div>

  <div class="container">
    <div class="grid">
      <div class="card">
        <div class="card-title">💧 Soil Moisture</div>
        <div class="card-value" id="moisture">--</div>
        <div class="card-subtitle">Field capacity percentage</div>
      </div>
      
      <div class="card">
        <div class="card-title">🌡️ Temperature</div>
        <div class="card-value" id="temperature">--</div>
        <div class="card-subtitle" id="tempStatus">Ambient temperature</div>
      </div>
      
      <div class="card">
        <div class="card-title">💨 Humidity</div>
        <div class="card-value" id="humidity">--</div>
        <div class="card-subtitle" id="humidStatus">Relative humidity</div>
      </div>
      
      <div class="card weather-card">
        <div class="card-title">🌦️ Weather Forecast</div>
        <div id="weather" style="font-size: 14px; line-height: 1.6;">Loading...</div>
      </div>
      
      <div class="card irrigation-card">
        <div class="card-title">⏰ Next Irrigation</div>
        <div class="card-value" id="nextIrrigation" style="font-size: 20px;">Calculating...</div>
      </div>
      
      <div class="card crop-soil-card">
        <div class="card-title">🌾 Current Configuration</div>
        <div style="font-size: 14px; line-height: 1.8;">
          <strong>Crop:</strong> <span id="currentCrop">--</span><br>
          <strong>Soil:</strong> <span id="currentSoil">--</span><br>
          <strong>Optimal Range:</strong> <span id="optimalRange">--</span><br>
          <strong>Critical Low:</strong> <span id="criticalLow">--</span>
        </div>
      </div>
    </div>

    <div class="status" id="status">Loading sensor data...</div>

    <div class="legend">
      <div class="legend-title">Map Legend - Moisture Status</div>
      <div class="legend-item">
        <div class="legend-color" style="background: red;"></div>
        <span>Critical - Below threshold, immediate action needed</span>
      </div>
      <div class="legend-item">
        <div class="legend-color" style="background: orange;"></div>
        <span>Low - Below optimal, irrigation recommended</span>
      </div>
      <div class="legend-item">
        <div class="legend-color" style="background: green;"></div>
        <span>Optimal - Perfect moisture level for crop</span>
      </div>
      <div class="legend-item">
        <div class="legend-color" style="background: blue;"></div>
        <span>Good - Adequate moisture, monitoring required</span>
      </div>
      <div class="legend-item">
        <div class="legend-color" style="background: violet;"></div>
        <span>High - Risk of overwatering</span>
      </div>
    </div>

    <button class="button" onclick="refreshData()">🔄 Refresh Data</button>
    <button class="button" onclick="location.href='/history'">📊 View History</button>
    
    <div class="update-time">Auto-update: <span id="countdown">10</span>s</div>
  </div>

  <script>
    function toggleTheme() {
      const currentTheme = document.documentElement.getAttribute('data-theme');
      const newTheme = currentTheme === 'dark' ? 'light' : 'dark';
      document.documentElement.setAttribute('data-theme', newTheme);
      localStorage.setItem('theme', newTheme);
      
      const icon = document.getElementById('theme-icon');
      const text = document.getElementById('theme-text');
      
      if (newTheme === 'dark') {
        icon.textContent = '☀️';
        text.textContent = 'Light Mode';
      } else {
        icon.textContent = '🌙';
        text.textContent = 'Dark Mode';
      }
    }
    
    const savedTheme = localStorage.getItem('theme') || 'light';
    document.documentElement.setAttribute('data-theme', savedTheme);
    if (savedTheme === 'dark') {
      document.getElementById('theme-icon').textContent = '☀️';
      document.getElementById('theme-text').textContent = 'Light Mode';
    }

    const map = L.map('map').setView([)rawliteral" + 
    String(SENSOR_LATITUDE) + ", " + String(SENSOR_LONGITUDE) + 
    R"rawliteral(], 16);

    L.tileLayer('https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png', {
      attribution: '© OpenStreetMap contributors',
      maxZoom: 19
    }).addTo(map);

    let marker = null;
    let countdown = 10;

    function getMarkerIcon(color) {
      return L.icon({
        iconUrl: 'https://raw.githubusercontent.com/pointhi/leaflet-color-markers/master/img/marker-icon-2x-' + color + '.png',
        shadowUrl: 'https://cdnjs.cloudflare.com/ajax/libs/leaflet/1.9.4/images/marker-shadow.png',
        iconSize: [25, 41],
        iconAnchor: [12, 41],
        popupAnchor: [1, -34],
        shadowSize: [41, 41]
      });
    }

    function updateMarker(data) {
      const lat = )rawliteral" + String(SENSOR_LATITUDE) + R"rawliteral(;
      const lon = )rawliteral" + String(SENSOR_LONGITUDE) + R"rawliteral(;
      
      const popupContent = `
        <div style="text-align: center;">
          <h3 style="margin: 0 0 10px 0;">)rawliteral" + String(FIELD_NAME) + R"rawliteral(</h3>
          <div style="font-size: 13px; line-height: 1.8;">
            <strong>💧 Moisture:</strong> ${data.moisture.toFixed(1)}%<br>
            <strong>🌡️ Temp:</strong> ${data.temperature.toFixed(1)}°C<br>
            <strong>💨 Humidity:</strong> ${data.humidity.toFixed(1)}%<br>
            <strong>🕐 Updated:</strong> ${data.timestamp}<br>
            <strong>🌾 Crop:</strong> ${data.cropName}<br>
            <strong>🏞️ Soil:</strong> ${data.soilName}
          </div>
          <div style="margin-top: 10px; padding: 8px; background: ${data.markerColor}; color: white; border-radius: 5px; font-weight: bold;">
            ${data.status}
          </div>
        </div>
      `;

      if (marker) {
        marker.setIcon(getMarkerIcon(data.markerColor));
        marker.setPopupContent(popupContent);
      } else {
        marker = L.marker([lat, lon], {icon: getMarkerIcon(data.markerColor)})
          .addTo(map)
          .bindPopup(popupContent)
          .openPopup();
      }
    }

    function updateSettings() {
      const cropIndex = document.getElementById('cropSelect').value;
      const soilIndex = document.getElementById('soilSelect').value;
      
      fetch('/setConfig?crop=' + cropIndex + '&soil=' + soilIndex)
        .then(response => response.json())
        .then(data => {
          document.getElementById('thresholdDisplay').textContent = 
            `Optimal: ${data.optimalMin}-${data.optimalMax}% | Critical: ${data.criticalLow}%`;
          setTimeout(refreshData, 500);
        });
    }

    function refreshData() {
      fetch('/data')
        .then(response => response.json())
        .then(data => {
          document.getElementById('moisture').textContent = data.moisture.toFixed(1) + '%';
          document.getElementById('temperature').textContent = data.temperature.toFixed(1) + '°C';
          document.getElementById('humidity').textContent = data.humidity.toFixed(1) + '%';
          
          document.getElementById('tempStatus').textContent = data.dhtWorking ? 'Ambient temperature' : 'Using default value';
          document.getElementById('humidStatus').textContent = data.dhtWorking ? 'Relative humidity' : 'Using default value';

          let weatherText = 'Temp: ' + data.weatherTemp.toFixed(1) + '°C | ' + data.weatherDesc;
          if (data.rainExpected) {
            weatherText += '<br><strong>⚠️ Rain:</strong> ' + data.rainTime + ' (' + data.rainAmount.toFixed(1) + 'mm)';
          } else {
            weatherText += '<br>☀️ No rain in next 24h';
          }
          document.getElementById('weather').innerHTML = weatherText;
          document.getElementById('nextIrrigation').textContent = data.nextIrrigation;

          document.getElementById('currentCrop').textContent = data.cropName;
          document.getElementById('currentSoil').textContent = data.soilName;
          document.getElementById('optimalRange').textContent = data.optimalMin + '-' + data.optimalMax + '%';
          document.getElementById('criticalLow').textContent = data.criticalLow + '%';

          let statusDiv = document.getElementById('status');
          statusDiv.textContent = data.status;
          statusDiv.className = 'status';
          
          if (data.moisture < data.criticalLow) {
            statusDiv.classList.add('status-critical');
          } else if (data.moisture < data.optimalMin) {
            statusDiv.classList.add('status-low');
          } else if (data.moisture >= data.optimalMin && data.moisture <= data.optimalMax) {
            statusDiv.classList.add('status-optimal');
          } else if (data.moisture <= data.optimalMax + 10) {
            statusDiv.classList.add('status-good');
          } else {
            statusDiv.classList.add('status-moderate');
          }

          updateMarker(data);
          countdown = 10;
        })
        .catch(error => console.error('Error:', error));
    }

    function updateCountdown() {
      document.getElementById('countdown').textContent = countdown;
      countdown--;
      if (countdown < 0) {
        refreshData();
        countdown = 10;
      }
    }

    refreshData();
    setInterval(updateCountdown, 1000);
  </script>
</body>
</html>
)rawliteral";
  
  server.send(200, "text/html", html);
}

void handleData() {
  calculateNextIrrigation();
  
  String json = "{";
  json += "\"moisture\":" + String(currentMoisture) + ",";
  json += "\"temperature\":" + String(currentTemp) + ",";
  json += "\"humidity\":" + String(currentHumidity) + ",";
  json += "\"timestamp\":\"" + currentTimestamp + "\",";
  json += "\"status\":\"" + currentStatus + "\",";
  json += "\"latitude\":" + String(SENSOR_LATITUDE, 6) + ",";
  json += "\"longitude\":" + String(SENSOR_LONGITUDE, 6) + ",";
  json += "\"fieldName\":\"" + String(FIELD_NAME) + "\",";
  json += "\"markerColor\":\"" + getMarkerColor() + "\",";
  json += "\"cropName\":\"" + String(crops[currentCropIndex].name) + "\",";
  json += "\"soilName\":\"" + String(soils[currentSoilIndex].name) + "\",";
  json += "\"optimalMin\":" + String(OPTIMAL_MIN) + ",";
  json += "\"optimalMax\":" + String(OPTIMAL_MAX) + ",";
  json += "\"criticalLow\":" + String(MOISTURE_THRESHOLD) + ",";
  json += "\"rtcWorking\":" + String(rtcWorking ? "true" : "false") + ",";
  json += "\"dhtWorking\":" + String(dhtWorking ? "true" : "false") + ",";
  json += "\"weatherTemp\":" + String(weather.temperature) + ",";
  json += "\"weatherHumidity\":" + String(weather.humidity) + ",";
  json += "\"weatherDesc\":\"" + weather.description + "\",";
  json += "\"rainExpected\":" + String(weather.rainExpected ? "true" : "false") + ",";
  json += "\"rainAmount\":" + String(weather.rainAmount) + ",";
  json += "\"rainTime\":\"" + weather.rainTime + "\",";
  json += "\"nextIrrigation\":\"" + nextIrrigation + "\"";
  json += "}";
  
  server.send(200, "application/json", json);
}

void handleSetConfig() {
  if (server.hasArg("crop") && server.hasArg("soil")) {
    currentCropIndex = server.arg("crop").toInt();
    currentSoilIndex = server.arg("soil").toInt();
    
    // Validate indices
    if (currentCropIndex < 0 || currentCropIndex >= 10) currentCropIndex = 1;
    if (currentSoilIndex < 0 || currentSoilIndex >= 5) currentSoilIndex = 1;
    
    updateThresholds();
    
    String json = "{";
    json += "\"cropName\":\"" + String(crops[currentCropIndex].name) + "\",";
    json += "\"soilName\":\"" + String(soils[currentSoilIndex].name) + "\",";
    json += "\"optimalMin\":" + String(OPTIMAL_MIN) + ",";
    json += "\"optimalMax\":" + String(OPTIMAL_MAX) + ",";
    json += "\"criticalLow\":" + String(MOISTURE_THRESHOLD) + "";
    json += "}";
    
    server.send(200, "application/json", json);
  } else {
    server.send(400, "text/plain", "Missing parameters");
  }
}

void handleHistory() {
  String html = "<!DOCTYPE html><html><head><title>History</title>";
  html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
  html += "<style>";
  // Hardcoded Dark Mode Variables
  html += ":root{--bg:#1a1a1a;--card:#2d2d2d;--text:#e0e0e0;--border:#404040;}";
  html += "body{font-family:Arial;background:var(--bg);color:var(--text);padding:20px;margin:0;}";
  html += ".header{background:linear-gradient(135deg,#764ba2,#667eea);color:white;padding:20px;text-align:center;margin:-20px -20px 20px;border-radius:15px 15px 0 0;}";
  html += ".container{max-width:1000px;margin:0 auto;background:var(--card);border-radius:15px;padding:20px;box-shadow:0 4px 6px rgba(0,0,0,0.5);border:1px solid var(--border);}";
  html += "table{width:100%;border-collapse:collapse;margin:20px 0;}";
  html += "th{background:#764ba2;color:white;padding:12px;text-align:left;font-size:14px;}";
  html += "td{padding:10px;border-bottom:1px solid var(--border);font-size:14px;}";
  html += "tr:hover{background:rgba(255,255,255,0.05);}"; 
  html += ".button-container{display:flex; justify-content:center; align-items:center; margin-top:20px;}";
  html += ".button{padding:15px 30px; background:linear-gradient(135deg,#764ba2,#667eea);color:white;text-align:center;text-decoration:none;border-radius:10px;font-weight:bold;}";
  html += "</style></head><body>";
  
  html += "<div class='container'>";
  html += "<div class='header'><h2>Sensor History</h2></div>";
  html += "<table><tr><th>Time</th><th>Moisture</th><th>Temp</th><th>Humidity</th><th>Status</th></tr>";
  
  for (int i = 0; i < dataCount; i++) {
    int idx = (dataIndex - 1 - i + 20) % 20;
    html += "<tr>";
    html += "<td>" + dataBuffer[idx].timestamp + "</td>";
    html += "<td>" + String(dataBuffer[idx].moisture, 1) + "%</td>";
    html += "<td>" + String(dataBuffer[idx].temperature, 1) + "&deg;C</td>";
    html += "<td>" + String(dataBuffer[idx].humidity, 1) + "%</td>";
    html += "<td>" + dataBuffer[idx].status + "</td>";
    html += "</tr>";
  }
  
  html += "</table>";
  
  // Clean, single button centered at the bottom
  html += "<div class='button-container'>";
  html += "<a href='/' class='button'>Back to Dashboard</a>";
  html += "</div>";
  
  html += "</div>"; // End container
  html += "</body></html>";
  
  server.send(200, "text/html", html);
}

void handleNotFound() {
  server.send(404, "text/html", "<h1>404 - Not Found</h1>");
}

// ==========================================
// MAIN SETUP & LOOP
// ==========================================

void setup() {
  Serial.begin(115200);
  delay(2000);
  
  Serial.println("\n====================================");
  Serial.println("  SMART IRRIGATION - ADVANCED");
  Serial.println("  GPS + Crop/Soil + Dark Mode");
  Serial.println("  VIT Chennai");
  Serial.println("====================================\n");
  
  // Load saved settings
  preferences.begin("irrigation", false);
  currentCropIndex = preferences.getInt("cropIndex", 1);
  currentSoilIndex = preferences.getInt("soilIndex", 1);
  preferences.end();
  
  updateThresholds();
  
  // Initialize sensors
  Serial.println("[INIT] Initializing sensors...");
  dht.begin();
  delay(2000);
  
  float testTemp = dht.readTemperature();
  dhtWorking = !(isnan(testTemp) || testTemp < -40 || testTemp > 80);
  Serial.println(dhtWorking ? "[OK] DHT11 initialized" : "[WARNING] DHT11 not responding");
  
  Wire.begin();
  if (!rtc.begin()) {
    Serial.println("[ERROR] Could not find DS3231 RTC!");
    rtcWorking = false;
  } else {
    DateTime now = rtc.now();

    if (now.year() < 2020 || now.year() > 2100) {
      rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
      rtcWorking = true; 
    } else {
      rtcWorking = true;
    }
    Serial.println(rtcWorking ? "[OK] RTC initialized" : "[WARNING] RTC time invalid");
  }
  
  analogReadResolution(12);
  Serial.println("[OK] ADC configured");
  
  // GPS Location
  Serial.println("\n[INFO] GPS Location:");
  Serial.print("  Field: "); Serial.println(FIELD_NAME);
  Serial.print("  Latitude: "); Serial.println(SENSOR_LATITUDE, 6);
  Serial.print("  Longitude: "); Serial.println(SENSOR_LONGITUDE, 6);
  
  // WiFi connection
  Serial.println("\n[INIT] Connecting to WiFi...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 40) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("[OK] WiFi connected");
    Serial.print("[INFO] IP Address: ");
    Serial.println(WiFi.localIP());

    // ==========================================
    // INTERNET TIME SYNC (NTP) FOR IST
    // ==========================================
    Serial.println("\n[INIT] Syncing time with Internet (NTP)...");
    
    // Set Timezone to IST (UTC + 5:30)
    // 5 hours * 3600 seconds + 30 minutes * 60 seconds = 19800 seconds offset
    configTime(19800, 0, "pool.ntp.org", "time.nist.gov");
    
    struct tm timeinfo;
    if (getLocalTime(&timeinfo, 10000)) { // Wait up to 10 seconds for time sync
      Serial.println("[OK] Time synchronized from Internet");
      
      // Program the accurate internet time directly into your physical RTC module!
      if (rtcWorking) {
        rtc.adjust(DateTime(timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday, 
                            timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec));
        Serial.println("[OK] DS3231 RTC Module Updated with exact Network Time");
      }
    } else {
      Serial.println("[WARNING] Internet Time Sync Failed. Relying on RTC battery.");
    }

  } else {
    Serial.println("[ERROR] WiFi connection failed!");
  }
  
  // Start web server
  Serial.println("\n[INIT] Starting web server...");
  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/setConfig", handleSetConfig);
  server.on("/history", handleHistory);
  server.onNotFound(handleNotFound); 
  server.begin();
  Serial.println("[OK] Web server started");
  
  // Initial readings
  readSensors();
  if (WiFi.status() == WL_CONNECTED) fetchWeather();
  
  Serial.println("\n====================================");
  Serial.println("  SYSTEM READY");
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("  URL: http://");
    Serial.println(WiFi.localIP());
  }
  Serial.println("====================================\n");
}

void loop() {
  server.handleClient();
  
  static unsigned long lastSensorRead = 0;
  if (millis() - lastSensorRead >= 30000) {
    readSensors();
    lastSensorRead = millis();
  }
  
  static unsigned long lastWeatherUpdate = 0;
  if (millis() - lastWeatherUpdate >= 600000) {
    if (WiFi.status() == WL_CONNECTED) {
      fetchWeather();
      lastWeatherUpdate = millis();
    }
  }
}
