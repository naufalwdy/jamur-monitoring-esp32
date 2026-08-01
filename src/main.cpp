#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <ElegantOTA.h>
#include <FS.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ESPmDNS.h>
#include <time.h>
#include <Preferences.h>
#include <esp_task_wdt.h>

#define WDT_TIMEOUT 15

// Serial Buffer
const byte numChars = 255;
char receivedChars[numChars];
byte ndx = 0;

// WiFi credentials
const char *ssid     = "Yoshiki";
const char *pass     = "11111111";
const char *ap_ssid  = "Jamur_Monitoring";
const char *ap_pass  = "12345678";

// NTP
const char *ntpServer        = "pool.ntp.org";
const long  gmtOffset_sec    = 28800; // GMT+8
const int   daylightOffset_sec = 0;

// Firebase REST
const char *FB_HOST = "https://monitoring-jamur-51ece-default-rtdb.asia-southeast1.firebasedatabase.app";

// Web server & WebSocket
AsyncWebServer server(80);
AsyncWebSocket ws("/ws");
Preferences prefs;

// Sensor data
int   CO2 = 0;
float suhu = 0, kelembaban = 0, suhuEvap = 0;
int   blowerMode = 0, blowerStatus = 0,
      compMode   = 0, compStatus   = 0,
      exhaustMode= 0, exhaustStatus= 0,
      mistMode   = 0, mistStatus   = 0;

// Setpoints
float setTempMin = 20, setTempMax = 28;
float setHumMin  = 80, setHumMax  = 95;
int   setCO2Min  = 600, setCO2Max = 1200;
float setEvapMin = 5,  setEvapMax = 15;

// Logging intervals
unsigned long lastLog2m = 0, lastLog1h = 0;
const unsigned long LOG_2M    = 120000;
const unsigned long LOG_1H    = 3600000;

// 1-hour average accumulators
unsigned long lastSample1m = 0;
const unsigned long SAMPLE_1M = 60000;
int   sampleCount1h = 0;
long  sumCO2 = 0;
float sumTemp = 0, sumHum = 0, sumEvap = 0;

// WiFi reconnect
unsigned long lastWiFiCheck = 0;
const unsigned long WIFI_CHECK_INTERVAL = 30000;

// Command polling
unsigned long lastCmdPoll = 0;
const unsigned long CMD_POLL_INTERVAL = 2000;

// ─── Firebase HTTP helpers ────────────────────────────────────────────────────
bool fbPUT(const String &path, const String &body) {
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.begin(client, String(FB_HOST) + path + ".json");
  http.addHeader("Content-Type", "application/json");
  int code = http.PUT(body);
  if (code != 200) Serial.printf("[FB PUT ERR] %d %s\n", code, http.getString().c_str());
  http.end();
  return code == 200;
}

bool fbPOST(const String &path, const String &body) {
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.begin(client, String(FB_HOST) + path + ".json");
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(body);
  if (code != 200) Serial.printf("[FB POST ERR] %d\n", code);
  http.end();
  return code == 200;
}

String fbGET(const String &path) {
  if (WiFi.status() != WL_CONNECTED) return "";
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.begin(client, String(FB_HOST) + path + ".json");
  int code = http.GET();
  String resp = (code == 200) ? http.getString() : "";
  http.end();
  return resp;
}

bool fbDELETE(const String &path) {
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.begin(client, String(FB_HOST) + path + ".json");
  int code = http.sendRequest("DELETE");
  http.end();
  return code == 200;
}

// ─── Forward declarations ─────────────────────────────────────────────────────
void parseData(String data);

// ─── State broadcast ──────────────────────────────────────────────────────────
void broadcastState() {
  String j = "{";
  j += "\"sensors\":{\"co2\":"  + String(CO2);
  j += ",\"temp\":"  + String(suhu, 2);
  j += ",\"hum\":"   + String(kelembaban, 2);
  j += ",\"evap\":"  + String(suhuEvap, 2) + "}";
  j += ",\"actuators\":{";
  j += "\"blower\":{\"mode\":\"" + String(blowerMode==1?"manual":"auto") + "\",\"state\":" + (blowerStatus?"true":"false") + "}";
  j += ",\"compressor\":{\"mode\":\"" + String(compMode==1?"manual":"auto") + "\",\"state\":" + (compStatus?"true":"false") + "}";
  j += ",\"exhaust\":{\"mode\":\"" + String(exhaustMode==1?"manual":"auto") + "\",\"state\":" + (exhaustStatus?"true":"false") + "}";
  j += ",\"mistmaker\":{\"mode\":\"" + String(mistMode==1?"manual":"auto") + "\",\"state\":" + (mistStatus?"true":"false") + "}}";
  j += ",\"setpoints\":{";
  j += "\"tempMin\":"  + String(setTempMin, 1);
  j += ",\"tempMax\":" + String(setTempMax, 1);
  j += ",\"humMin\":"  + String(setHumMin, 1);
  j += ",\"humMax\":"  + String(setHumMax, 1);
  j += ",\"co2Min\":"  + String(setCO2Min);
  j += ",\"co2Max\":"  + String(setCO2Max);
  j += ",\"evapMin\":" + String(setEvapMin, 1);
  j += ",\"evapMax\":" + String(setEvapMax, 1) + "}}";

  // Kirim ke Firebase
  if (fbPUT("/state", j)) {
    Serial.println("[Firebase OK] /state updated");
  }
  // Broadcast ke klien WebSocket lokal
  ws.textAll(j);
}

// ─── Log push ────────────────────────────────────────────────────────────────
void pushLog(const char *node, int co2v, float tv, float hv, float ev) {
  struct tm ti;
  char ts[30];
  if (!getLocalTime(&ti)) sprintf(ts, "Offline_%lu", millis()/1000);
  else strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &ti);

  String body = "{\"date\":\"" + String(ts) + "\",\"co2\":" + String(co2v) +
                ",\"temp\":" + String(tv,2) + ",\"hum\":" + String(hv,2) +
                ",\"evap\":" + String(ev,2) + "}";
  String path = String("/logs/") + node;

  if (WiFi.status() == WL_CONNECTED) {
    fbPOST(path, body);
  } else {
    // Simpan offline ke LittleFS
    if (!LittleFS.exists("/offline_queue.txt")) {
      File f = LittleFS.open("/offline_queue.txt","w"); if(f) f.close();
    }
    File f = LittleFS.open("/offline_queue.txt","a");
    if (f) {
      if (f.size() > 102400) { f.close(); LittleFS.remove("/offline_queue.txt"); f = LittleFS.open("/offline_queue.txt","a"); }
      if (f) { f.print(path); f.print("|"); f.println(body); f.close(); }
    }
  }
}

// ─── Offline queue sync ───────────────────────────────────────────────────────
void syncOfflineQueue() {
  if (!LittleFS.exists("/offline_queue.txt")) return;
  File file = LittleFS.open("/offline_queue.txt","r");
  if (!file || file.size() == 0) { if(file) file.close(); return; }

  Serial.println("Sinkronisasi data offline...");
  bool allOk = true;
  File tmp = LittleFS.open("/temp_q.txt","w");

  while (file.available()) {
    String line = file.readStringUntil('\n'); line.trim();
    if (line.length() == 0) continue;
    int d = line.indexOf('|');
    if (d < 0) continue;
    String path = line.substring(0, d);
    String body = line.substring(d+1);
    if (allOk && fbPOST(path, body)) {
      Serial.println("Tersinkron: " + path);
    } else { allOk = false; if(tmp) tmp.println(line); }
  }
  file.close(); if(tmp) tmp.close();
  LittleFS.remove("/offline_queue.txt");
  if (!allOk) LittleFS.rename("/temp_q.txt", "/offline_queue.txt");
  else LittleFS.remove("/temp_q.txt");
}

// ─── Command polling dari Firebase ───────────────────────────────────────────
void pollCommands() {
  // Ambil semua perintah di /commands, proses, lalu hapus
  String resp = fbGET("/commands");
  if (resp == "" || resp == "null") return;

  // Cari semua entry: {"key":"CMD,..."} 
  // Format: {"-Nxxx":"CMD,...","-Nyyy":"SET,..."}
  int pos = 0;
  while (true) {
    int keyStart = resp.indexOf('"', pos);
    if (keyStart < 0) break;
    int keyEnd = resp.indexOf('"', keyStart + 1);
    if (keyEnd < 0) break;
    String key = resp.substring(keyStart + 1, keyEnd);

    int valStart = resp.indexOf('"', keyEnd + 1);
    if (valStart < 0) break;
    int valEnd = resp.indexOf('"', valStart + 1);
    if (valEnd < 0) break;
    String val = resp.substring(valStart + 1, valEnd);
    pos = valEnd + 1;

    if (key.length() > 0 && !key.startsWith("-")) break; // bukan firebase key

    if (val.startsWith("CMD,") || val.startsWith("SET,")) {
      Serial.println("[CMD] " + val);
      Serial2.println(val);
      if (val.startsWith("SET,")) parseData(val);
    }

    // Hapus perintah setelah diproses
    fbDELETE("/commands/" + key);
  }
}

// ─── Parse data dari Arduino Mega ────────────────────────────────────────────
void parseData(String data) {
  if (data.startsWith("DAT,")) {
    data.remove(0, 4);
    int p[11]; p[0] = data.indexOf(',');
    for (int i=1;i<11;i++) p[i]=data.indexOf(',',p[i-1]+1);
    if (p[0]==-1||p[10]==-1) return;
    CO2         = data.substring(0,p[0]).toInt();
    suhu        = data.substring(p[0]+1,p[1]).toFloat();
    kelembaban  = data.substring(p[1]+1,p[2]).toFloat();
    suhuEvap    = data.substring(p[2]+1,p[3]).toFloat();
    blowerMode  = data.substring(p[3]+1,p[4]).toInt();
    blowerStatus= data.substring(p[4]+1,p[5]).toInt();
    compMode    = data.substring(p[5]+1,p[6]).toInt();
    compStatus  = data.substring(p[6]+1,p[7]).toInt();
    exhaustMode = data.substring(p[7]+1,p[8]).toInt();
    exhaustStatus=data.substring(p[8]+1,p[9]).toInt();
    mistMode    = data.substring(p[9]+1,p[10]).toInt();
    mistStatus  = data.substring(p[10]+1).toInt();
    broadcastState();

  } else if (data.startsWith("SET,")) {
    data.remove(0, 4);
    int p[7]; p[0] = data.indexOf(',');
    for (int i=1;i<7;i++) p[i]=data.indexOf(',',p[i-1]+1);
    if (p[0]==-1||p[6]==-1) return;
    setTempMin = data.substring(0,p[0]).toFloat();
    setTempMax = data.substring(p[0]+1,p[1]).toFloat();
    setHumMin  = data.substring(p[1]+1,p[2]).toFloat();
    setHumMax  = data.substring(p[2]+1,p[3]).toFloat();
    setCO2Min  = data.substring(p[3]+1,p[4]).toInt();
    setCO2Max  = data.substring(p[4]+1,p[5]).toInt();
    setEvapMin = data.substring(p[5]+1,p[6]).toFloat();
    setEvapMax = data.substring(p[6]+1).toFloat();
    prefs.putFloat("tMin",setTempMin); prefs.putFloat("tMax",setTempMax);
    prefs.putFloat("hMin",setHumMin);  prefs.putFloat("hMax",setHumMax);
    prefs.putInt("cMin",setCO2Min);    prefs.putInt("cMax",setCO2Max);
    prefs.putFloat("eMin",setEvapMin); prefs.putFloat("eMax",setEvapMax);
    broadcastState();
  }
}

// ─── Setup ────────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  Serial2.begin(115200, SERIAL_8N1, 16, 17);
  LittleFS.begin(true);

  prefs.begin("config", false);
  setTempMin = prefs.getFloat("tMin", 20.0);
  setTempMax = prefs.getFloat("tMax", 28.0);
  setHumMin  = prefs.getFloat("hMin", 80.0);
  setHumMax  = prefs.getFloat("hMax", 95.0);
  setCO2Min  = prefs.getInt("cMin",  600);
  setCO2Max  = prefs.getInt("cMax", 1200);
  setEvapMin = prefs.getFloat("eMin", 5.0);
  setEvapMax = prefs.getFloat("eMax",15.0);

  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(ap_ssid, ap_pass);
  Serial.print("AP IP: "); Serial.println(WiFi.softAPIP());

  WiFi.begin(ssid, pass);
  int r = 0;
  while (WiFi.status() != WL_CONNECTED && r++ < 20) { delay(500); Serial.print("."); }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("WiFi Connected! IP Address: "); Serial.println(WiFi.localIP());
  } else {
    Serial.println("Gagal konek WiFi. Mode AP aktif.");
  }

  if (MDNS.begin("jamur")) Serial.println("mDNS berjalan! Akses via http://jamur.local");

  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
  Serial.print("Sinkronisasi waktu NTP");
  struct tm ti; unsigned long t0 = millis();
  while (!getLocalTime(&ti) && millis()-t0 < 10000) { delay(500); Serial.print("."); }
  if (getLocalTime(&ti))
    Serial.printf("\nWaktu sinkron: %04d-%02d-%02d %02d:%02d:%02d\n",
      ti.tm_year+1900, ti.tm_mon+1, ti.tm_mday, ti.tm_hour, ti.tm_min, ti.tm_sec);
  else
    Serial.println("\nGAGAL sinkron NTP.");

  server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html");
  ElegantOTA.begin(&server);
  server.begin();

  esp_task_wdt_init(WDT_TIMEOUT, true);
  esp_task_wdt_add(NULL);
  Serial.println("ESP32 siap!");
}

// ─── Loop ─────────────────────────────────────────────────────────────────────
void loop() {
  esp_task_wdt_reset();

  // WiFi reconnect + NTP re-sync
  static bool wasDisconnected = false;
  if (WiFi.status() != WL_CONNECTED) {
    if (millis() - lastWiFiCheck >= WIFI_CHECK_INTERVAL) {
      Serial.printf("WiFi terputus, reconnect ke %s...\n", ssid);
      WiFi.disconnect(); WiFi.begin(ssid, pass);
      lastWiFiCheck = millis(); wasDisconnected = true;
    }
  } else if (wasDisconnected) {
    wasDisconnected = false;
    Serial.println("[WiFi] Reconnected! Re-sync NTP...");
    configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
    struct tm ti; unsigned long t0 = millis();
    while (!getLocalTime(&ti) && millis()-t0 < 8000) delay(300);
    if (getLocalTime(&ti))
      Serial.printf("[NTP] Sinkron: %04d-%02d-%02d %02d:%02d:%02d\n",
        ti.tm_year+1900, ti.tm_mon+1, ti.tm_mday, ti.tm_hour, ti.tm_min, ti.tm_sec);
  }

  unsigned long now = millis();

  // Polling command dari Firebase setiap 2 detik
  if (WiFi.status() == WL_CONNECTED && now - lastCmdPoll >= CMD_POLL_INTERVAL) {
    lastCmdPoll = now;
    pollCommands();
  }

  // Sinkron data offline setiap 15 detik
  static unsigned long lastSync = 0;
  if (WiFi.status() == WL_CONNECTED && now - lastSync >= 15000) {
    lastSync = now;
    syncOfflineQueue();
  }

  // Baca data dari Arduino Mega
  while (Serial2.available() > 0) {
    char rc = Serial2.read();
    if (rc != '\n') {
      if (ndx < numChars - 1) receivedChars[ndx++] = rc;
    } else {
      receivedChars[ndx] = '\0'; ndx = 0;
      if (strlen(receivedChars) > 0) parseData(String(receivedChars));
    }
  }

  now = millis();

  // Sampling untuk rata-rata 1 jam
  if (now - lastSample1m >= SAMPLE_1M) {
    lastSample1m = now;
    sumCO2 += CO2; sumTemp += suhu; sumHum += kelembaban; sumEvap += suhuEvap;
    sampleCount1h++;
  }

  // Log 2 menit
  if (now - lastLog2m >= LOG_2M) {
    lastLog2m = now;
    pushLog("2m", CO2, suhu, kelembaban, suhuEvap);
  }

  // Log 1 jam
  if (now - lastLog1h >= LOG_1H) {
    lastLog1h = now;
    int   ac = sampleCount1h>0 ? sumCO2/sampleCount1h : CO2;
    float at = sampleCount1h>0 ? sumTemp/sampleCount1h : suhu;
    float ah = sampleCount1h>0 ? sumHum/sampleCount1h  : kelembaban;
    float ae = sampleCount1h>0 ? sumEvap/sampleCount1h : suhuEvap;
    pushLog("1h", ac, at, ah, ae);
    sumCO2=0; sumTemp=0; sumHum=0; sumEvap=0; sampleCount1h=0;
  }

  ElegantOTA.loop();
  ws.cleanupClients();
}
