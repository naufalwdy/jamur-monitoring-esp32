#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <ElegantOTA.h>
#include <FS.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <time.h>
#include <Preferences.h>
#include <FirebaseESP32.h>
#include <esp_task_wdt.h>

#define WDT_TIMEOUT 15

// Serial Buffer
const byte numChars = 255;
char receivedChars[numChars];
byte ndx = 0;


FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;
FirebaseData fbdoStream;

const char *ssid = "Circle Kiri 4G";
const char *ap_ssid = "Jamur_Monitoring";
const char *ap_pass = "12345678";
const char *pass = "kamarkiri";

const char *ntpServer = "pool.ntp.org";
const long gmtOffset_sec = 28800; // GMT+8 (WITA)
const int daylightOffset_sec = 0;

AsyncWebServer server(80);
AsyncWebSocket ws("/ws");
Preferences prefs;

int CO2 = 0;
float suhu = 0, kelembaban = 0, suhuEvap = 0;
int blowerMode = 0, blowerStatus = 0, compMode = 0, compStatus = 0,
    exhaustMode = 0, exhaustStatus = 0, mistMode = 0, mistStatus = 0;

// Setpoints dari Mega
float setTempMin = 20, setTempMax = 28, setHumMin = 80, setHumMax = 95;
int setCO2Min = 600, setCO2Max = 1200;
float setEvapMin = 5, setEvapMax = 15;

// Interval logging
unsigned long lastLog10m = 0, lastLog1h = 0;
const unsigned long LOG_10M = 600000;  // 10 menit
const unsigned long LOG_1H = 3600000;  // 1 jam

// Accumulator untuk rata-rata 1 jam
unsigned long lastSample1m = 0;
const unsigned long SAMPLE_1M = 60000; // 1 menit
int sampleCount1h = 0;
long sumCO2 = 0;
float sumTemp = 0, sumHum = 0, sumEvap = 0;

// Variabel untuk auto-reconnect WiFi
unsigned long lastWiFiCheck = 0;
const unsigned long WIFI_CHECK_INTERVAL = 30000; // Cek koneksi setiap 30 detik

void pushLogToFirebase(const char *node, int co2_val, float temp_val, float hum_val, float evap_val) {
  struct tm timeinfo;
  char timeStr[30];
  if (!getLocalTime(&timeinfo)) {
    sprintf(timeStr, "Offline_%lu_sec", millis() / 1000);
  } else {
    strftime(timeStr, sizeof(timeStr), "%Y-%m-%d %H:%M:%S", &timeinfo);
  }
  
  FirebaseJson json;
  json.set("date", timeStr);
  json.set("co2", String(co2_val));
  json.set("temp", String(temp_val, 2));
  json.set("hum", String(hum_val, 2));
  json.set("evap", String(evap_val, 2));
  
  String jsonStr;
  json.toString(jsonStr, false);
  
  String path = String("/logs/") + node;
  
  if (WiFi.status() == WL_CONNECTED && Firebase.ready()) {
    Firebase.pushJSON(fbdo, path.c_str(), json);
  } else {
    File file = LittleFS.open("/offline_queue.txt", "a");
    if (file) {
      if (file.size() > 102400) { // Batas 100KB agar internal storage tidak penuh
        file.close();
        LittleFS.remove("/offline_queue.txt");
        file = LittleFS.open("/offline_queue.txt", "a");
      }
      if (file) {
        file.print(path);
        file.print("|");
        file.println(jsonStr);
        file.close();
        Serial.println("Koneksi terputus. Data disimpan di buffer lokal.");
      }
    }
  }
}

void broadcastState() {
  FirebaseJson json;
  json.set("sensors/co2", CO2);
  json.set("sensors/temp", suhu);
  json.set("sensors/hum", kelembaban);
  json.set("sensors/evap", suhuEvap);

  json.set("actuators/blower/mode", blowerMode == 1 ? "manual" : "auto");
  json.set("actuators/blower/state", blowerStatus == 1);
  json.set("actuators/compressor/mode", compMode == 1 ? "manual" : "auto");
  json.set("actuators/compressor/state", compStatus == 1);
  json.set("actuators/exhaust/mode", exhaustMode == 1 ? "manual" : "auto");
  json.set("actuators/exhaust/state", exhaustStatus == 1);
  json.set("actuators/mistmaker/mode", mistMode == 1 ? "manual" : "auto");
  json.set("actuators/mistmaker/state", mistStatus == 1);

  json.set("setpoints/tempMin", setTempMin);
  json.set("setpoints/tempMax", setTempMax);
  json.set("setpoints/humMin", setHumMin);
  json.set("setpoints/humMax", setHumMax);
  json.set("setpoints/co2Min", setCO2Min);
  json.set("setpoints/co2Max", setCO2Max);
  json.set("setpoints/evapMin", setEvapMin);
  json.set("setpoints/evapMax", setEvapMax);
  
  Firebase.setJSON(fbdo, "/state", json);
}

void parseData(String data) {
  if (data.startsWith("DAT,")) {
    data.remove(0, 4);
    int p[11];
    p[0] = data.indexOf(',');
    for (int i = 1; i < 11; i++)
      p[i] = data.indexOf(',', p[i - 1] + 1);
    if (p[0] == -1 || p[10] == -1)
      return;

    CO2 = data.substring(0, p[0]).toInt();
    suhu = data.substring(p[0] + 1, p[1]).toFloat();
    kelembaban = data.substring(p[1] + 1, p[2]).toFloat();
    suhuEvap = data.substring(p[2] + 1, p[3]).toFloat();
    blowerMode = data.substring(p[3] + 1, p[4]).toInt();
    blowerStatus = data.substring(p[4] + 1, p[5]).toInt();
    compMode = data.substring(p[5] + 1, p[6]).toInt();
    compStatus = data.substring(p[6] + 1, p[7]).toInt();
    exhaustMode = data.substring(p[7] + 1, p[8]).toInt();
    exhaustStatus = data.substring(p[8] + 1, p[9]).toInt();
    mistMode = data.substring(p[9] + 1, p[10]).toInt();
    mistStatus = data.substring(p[10] + 1).toInt();
    broadcastState();

  } else if (data.startsWith("SET,")) {
    data.remove(0, 4);
    int p[7];
    p[0] = data.indexOf(',');
    for (int i = 1; i < 7; i++)
      p[i] = data.indexOf(',', p[i - 1] + 1);
    if (p[0] == -1 || p[6] == -1)
      return;

    setTempMin = data.substring(0, p[0]).toFloat();
    setTempMax = data.substring(p[0] + 1, p[1]).toFloat();
    setHumMin = data.substring(p[1] + 1, p[2]).toFloat();
    setHumMax = data.substring(p[2] + 1, p[3]).toFloat();
    setCO2Min = data.substring(p[3] + 1, p[4]).toInt();
    setCO2Max = data.substring(p[4] + 1, p[5]).toInt();
    setEvapMin = data.substring(p[5] + 1, p[6]).toFloat();
    setEvapMax = data.substring(p[6] + 1).toFloat();
    
    // Simpan ke memori NVS (Preferences)
    prefs.putFloat("tMin", setTempMin);
    prefs.putFloat("tMax", setTempMax);
    prefs.putFloat("hMin", setHumMin);
    prefs.putFloat("hMax", setHumMax);
    prefs.putInt("cMin", setCO2Min);
    prefs.putInt("cMax", setCO2Max);
    prefs.putFloat("eMin", setEvapMin);
    prefs.putFloat("eMax", setEvapMax);

    broadcastState(); // Kirim setpoint ke semua klien website
  }
}

void streamCallback(StreamData data) {
  if (data.dataType() == "string") {
    String cmd = data.stringData();
    // CMD/SET will be sent to Serial2
    if (cmd.startsWith("CMD,") || cmd.startsWith("SET,")) {
      Serial2.println(cmd);
      if (cmd.startsWith("SET,")) {
        parseData(cmd);
      }
    }
  }
}

void streamTimeoutCallback(bool timeout) {
  if (timeout) {
    Serial.println("Firebase stream timeout, reconnecting...");
  }
}

void setup() {
  Serial.begin(115200);
  Serial2.begin(115200, SERIAL_8N1, 16, 17);
  LittleFS.begin(true);

  // Load Setpoints dari NVS
  prefs.begin("config", false);
  setTempMin = prefs.getFloat("tMin", 20.0);
  setTempMax = prefs.getFloat("tMax", 28.0);
  setHumMin = prefs.getFloat("hMin", 80.0);
  setHumMax = prefs.getFloat("hMax", 95.0);
  setCO2Min = prefs.getInt("cMin", 600);
  setCO2Max = prefs.getInt("cMax", 1200);
  setEvapMin = prefs.getFloat("eMin", 5.0);
  setEvapMax = prefs.getFloat("eMax", 15.0);

  WiFi.mode(WIFI_AP_STA);
  
  WiFi.softAP(ap_ssid, ap_pass);
  Serial.print("Access Point dimulai! IP AP: ");
  Serial.println(WiFi.softAPIP());

  WiFi.begin(ssid, pass);
  int retries = 0;
  while (WiFi.status() != WL_CONNECTED && retries < 15) {
    delay(500);
    Serial.print(".");
    retries++;
  }
  Serial.println("");
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("WiFi Connected! IP Address: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("Gagal terhubung ke WiFi, berjalan di Mode AP (192.168.4.1).");
  }

  if (MDNS.begin("jamur")) {
    Serial.println("mDNS berjalan! Akses via http://jamur.local");
  }

  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);

  // Serve Frontend Astro (lokal cadangan)
  server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html");

  // Inisialisasi Firebase
  config.api_key = "AIzaSyBf2Mnai6Iw50ENkJuNPX47yPZ3FVFfMYI";
  config.database_url = "https://monitoring-jamur-51ece-default-rtdb.asia-southeast1.firebasedatabase.app";
  config.signer.test_mode = true;
  
  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);
  
  // Start stream untuk mendengarkan perubahan dari Web (Firebase commands node)
  if (!Firebase.beginStream(fbdoStream, "/commands")) {
    Serial.println("Stream begin error: " + fbdoStream.errorReason());
  }
  Firebase.setStreamCallback(fbdoStream, streamCallback, streamTimeoutCallback);

  // ElegantOTA
  ElegantOTA.begin(&server);

  server.begin();

  // Inisialisasi WDT
  esp_task_wdt_init(WDT_TIMEOUT, true);
  esp_task_wdt_add(NULL);
}

void loop() {
  esp_task_wdt_reset();

  // Fitur Auto-Reconnect WiFi (Non-blocking)
  if (WiFi.status() != WL_CONNECTED && (millis() - lastWiFiCheck >= WIFI_CHECK_INTERVAL)) {
    Serial.println("Koneksi WiFi terputus. Mencoba menghubungkan ulang ke Circle Kiri 4G...");
    WiFi.disconnect();
    WiFi.begin(ssid, pass);
    lastWiFiCheck = millis();
  }

  unsigned long now = millis();

  // Sinkronisasi Data Offline
  static unsigned long lastQueueCheck = 0;
  if (WiFi.status() == WL_CONNECTED && Firebase.ready() && (now - lastQueueCheck >= 15000)) {
    lastQueueCheck = now;
    if (LittleFS.exists("/offline_queue.txt")) {
      File file = LittleFS.open("/offline_queue.txt", "r");
      if (file && file.size() > 0) {
        Serial.println("Menemukan data offline, mencoba upload ke Firebase...");
        bool allSuccess = true;
        File tempFile = LittleFS.open("/temp_queue.txt", "w");
        
        while (file.available()) {
          String line = file.readStringUntil('\n');
          line.trim();
          if (line.length() > 0) {
            int delim = line.indexOf('|');
            if (delim > 0) {
              String path = line.substring(0, delim);
              String jsonStr = line.substring(delim + 1);
              if (allSuccess) {
                FirebaseJson json;
                json.setJsonData(jsonStr);
                if (Firebase.pushJSON(fbdo, path.c_str(), json)) {
                  Serial.println("Offline tersinkron: " + path);
                } else {
                  allSuccess = false;
                  tempFile.println(line);
                }
              } else {
                tempFile.println(line);
              }
            }
          }
        }
        file.close();
        tempFile.close();
        
        if (allSuccess) {
          LittleFS.remove("/offline_queue.txt");
          LittleFS.remove("/temp_queue.txt");
          Serial.println("Semua antrean offline berhasil dikirim!");
        } else {
          LittleFS.remove("/offline_queue.txt");
          LittleFS.rename("/temp_queue.txt", "/offline_queue.txt");
        }
      } else if (file) {
        file.close();
      }
    }
  }

  while (Serial2.available() > 0) {
    char rc = Serial2.read();
    if (rc != '\n') {
      if (ndx < numChars - 1) {
        receivedChars[ndx++] = rc;
      }
    } else {
      receivedChars[ndx] = '\0';
      ndx = 0;
      if (strlen(receivedChars) > 0) {
        parseData(String(receivedChars));
      }
    }
  }

  now = millis();
  
  // Sampling data setiap 1 menit untuk rata-rata 1 jam
  if (now - lastSample1m >= SAMPLE_1M) {
    lastSample1m = now;
    sumCO2 += CO2;
    sumTemp += suhu;
    sumHum += kelembaban;
    sumEvap += suhuEvap;
    sampleCount1h++;
  }

  // Log 10 Menit (Live Snapshot)
  if (now - lastLog10m >= LOG_10M) {
    lastLog10m = now;
    pushLogToFirebase("10m", CO2, suhu, kelembaban, suhuEvap);
  }

  // Log 1 Jam (Nilai Rata-rata)
  if (now - lastLog1h >= LOG_1H) {
    lastLog1h = now;
    
    int avgCO2 = sampleCount1h > 0 ? (sumCO2 / sampleCount1h) : CO2;
    float avgTemp = sampleCount1h > 0 ? (sumTemp / sampleCount1h) : suhu;
    float avgHum = sampleCount1h > 0 ? (sumHum / sampleCount1h) : kelembaban;
    float avgEvap = sampleCount1h > 0 ? (sumEvap / sampleCount1h) : suhuEvap;
    
    pushLogToFirebase("1h", avgCO2, avgTemp, avgHum, avgEvap);
    
    // Reset accumulator
    sumCO2 = 0;
    sumTemp = 0;
    sumHum = 0;
    sumEvap = 0;
    sampleCount1h = 0;
  }

  ElegantOTA.loop();
  ws.cleanupClients();
}
