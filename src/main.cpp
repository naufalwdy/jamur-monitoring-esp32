#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <ElegantOTA.h>
#include <FS.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <time.h>

const char *ssid = "Circle Kiri 4G";
const char *pass = "kamarkiri";

const char *ntpServer = "pool.ntp.org";
const long gmtOffset_sec = 28800; // GMT+8 (WITA)
const int daylightOffset_sec = 0;

AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

int CO2 = 0;
float suhu = 0, kelembaban = 0, suhuEvap = 0;
int blowerMode = 0, blowerStatus = 0, compMode = 0, compStatus = 0,
    exhaustMode = 0, exhaustStatus = 0, mistMode = 0, mistStatus = 0;

// Setpoints dari Mega
float setTempMin = 20, setTempMax = 28, setHumMin = 80, setHumMax = 95;
int setCO2Min = 600, setCO2Max = 1200;
float setEvapMin = 5, setEvapMax = 15;

// Interval logging
unsigned long lastLog10m = 0, lastLog1h = 0, lastLog1d = 0;
const unsigned long LOG_10M = 600000;  // 10 menit
const unsigned long LOG_1H = 3600000;  // 1 jam
const unsigned long LOG_1D = 86400000; // 1 hari

void logData(const char *path) {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo))
    return;
  char timeStr[25];
  strftime(timeStr, sizeof(timeStr), "%Y-%m-%d %H:%M:%S", &timeinfo);

  bool fileExists = LittleFS.exists(path);
  File file = LittleFS.open(path, "a");
  if (file) {
    if (!fileExists || file.size() == 0) {
      file.print("Waktu,CO2 (ppm),Suhu (°C),Kelembaban (%),Evaporator (°C)\n");
    }
    file.printf("%s,%d,%.2f,%.2f,%.2f\n", timeStr, CO2, suhu, kelembaban,
                suhuEvap);
    file.close();
  }
}

void broadcastState() {
  String json = "{\"type\":\"update\",\"data\":{";
  json += "\"sensors\":{\"co2\":" + String(CO2) + ",\"temp\":" + String(suhu) +
          ",\"hum\":" + String(kelembaban) + ",\"evap\":" + String(suhuEvap) +
          "},";
  json += "\"actuators\":{";
  json += "\"blower\":{\"mode\":\"" +
          String(blowerMode == 1 ? "manual" : "auto") +
          "\",\"state\":" + String(blowerStatus == 1 ? "true" : "false") + "},";
  json += "\"compressor\":{\"mode\":\"" +
          String(compMode == 1 ? "manual" : "auto") +
          "\",\"state\":" + String(compStatus == 1 ? "true" : "false") + "},";
  json += "\"exhaust\":{\"mode\":\"" +
          String(exhaustMode == 1 ? "manual" : "auto") +
          "\",\"state\":" + String(exhaustStatus == 1 ? "true" : "false") +
          "},";
  json += "\"mistmaker\":{\"mode\":\"" +
          String(mistMode == 1 ? "manual" : "auto") +
          "\",\"state\":" + String(mistStatus == 1 ? "true" : "false") + "}},";
  json += "\"setpoints\":{";
  json += "\"tempMin\":" + String(setTempMin, 1) +
          ",\"tempMax\":" + String(setTempMax, 1) + ",";
  json += "\"humMin\":" + String(setHumMin, 1) +
          ",\"humMax\":" + String(setHumMax, 1) + ",";
  json += "\"co2Min\":" + String(setCO2Min) +
          ",\"co2Max\":" + String(setCO2Max) + ",";
  json += "\"evapMin\":" + String(setEvapMin, 1) +
          ",\"evapMax\":" + String(setEvapMax, 1);
  json += "}}}";
  ws.textAll(json);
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
    broadcastState(); // Kirim setpoint ke semua klien website
  }
}

void onWebSocketEvent(AsyncWebSocket *server, AsyncWebSocketClient *client,
                      AwsEventType type, void *arg, uint8_t *data, size_t len) {
  if (type == WS_EVT_CONNECT) {
    Serial.printf("WS Client terhubung: %u\n", client->id());
    broadcastState();
  } else if (type == WS_EVT_DISCONNECT) {
    Serial.printf("WS Client terputus: %u\n", client->id());
  } else if (type == WS_EVT_DATA) {
    AwsFrameInfo *info = (AwsFrameInfo *)arg;
    if (info->final && info->index == 0 && info->len == len &&
        info->opcode == WS_TEXT) {
      String msg = (char *)data;
      if (msg.startsWith("CMD,") || msg.startsWith("SET,")) {
        Serial2.println(msg);
        if (msg.startsWith("SET,")) {
          parseData(msg);
        }
      }
    }
  }
}

void setup() {
  Serial.begin(115200);
  Serial2.begin(115200, SERIAL_8N1, 16, 17);
  LittleFS.begin(true);

  WiFi.begin(ssid, pass);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("");
  Serial.print("WiFi Connected! IP Address: ");
  Serial.println(WiFi.localIP());

  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);

  // Serve Frontend Astro
  server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html");

  // WebSocket
  ws.onEvent(onWebSocketEvent);
  server.addHandler(&ws);

  // ElegantOTA
  ElegantOTA.begin(&server);

  server.begin();
}

void loop() {
  while (Serial2.available()) {
    String data = Serial2.readStringUntil('\n');
    data.trim();
    if (data.length() > 0)
      parseData(data);
  }

  unsigned long now = millis();
  if (now - lastLog10m >= LOG_10M) {
    lastLog10m = now;
    logData("/log_10m.csv");
  }
  if (now - lastLog1h >= LOG_1H) {
    lastLog1h = now;
    logData("/log_1h.csv");
  }
  if (now - lastLog1d >= LOG_1D) {
    lastLog1d = now;
    logData("/log_1d.csv");
  }

  ElegantOTA.loop();
  ws.cleanupClients();
}
