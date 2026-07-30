# 📡 Mushroom Cultivation IoT Gateway (ESP32)

This repository contains the firmware for the **Mushroom Cultivation System's IoT Gateway**, built primarily for the ESP32 microcontroller with standard serial integrations for an Arduino Mega (which handles heavy-duty latched relays). 

## 🏗️ Architecture

The system is designed for 24/7 high-reliability, functioning as the bridge between local environmental sensors/actuators and the Firebase Cloud Infrastructure.

- **ESP32 (Gateway)**: Handles internet connectivity (WiFi & Auto-Reconnect), Cloud Database syncing (Firebase), Data Logging, Over-The-Air (OTA) updates, and offline resilience (LittleFS).
- **Arduino Mega (Hardware Core)**: Connected via Serial2 (Baud 115200) to the ESP32. It handles the low-level LCD rendering and latching relay triggers using a non-blocking `millis()` state-machine to prevent heap fragmentation.

## ✨ Key Features

- **Hardware Watchdog Timer (WDT)**: Ensures the ESP32 automatically recovers (hard reset) in the event of unpredictable Wi-Fi/Library crashes exceeding 15 seconds.
- **Offline Data Logging (LittleFS)**: If internet connectivity drops, telemetry data is locally buffered into the ESP32's internal flash storage (up to 100KB limit to prevent bootlooping). Upon reconnection, this queue is automatically pushed to Firebase.
- **Non-Blocking Serial Communication**: Data transmission between ESP32 and Arduino Mega is managed using circular C-String buffers, eliminating the dreaded `String` heap fragmentation.
- **ElegantOTA**: Firmware can be updated over the air without needing a physical USB connection via the local network.
- **Memory-Safe Firebase JSON**: Deep integration with `FirebaseJson` for fast telemetry uploads and parameter parsing without dangerous memory concatenation.

## 🛠️ Configuration

### Dependencies
Built using **PlatformIO** (`platformio.ini`). Ensure the following libraries are installed:
- `mathieucarbou/ESPAsyncWebServer`
- `ayushsharma82/ElegantOTA`
- `mobizt/Firebase ESP32 Client`

### Setup Instructions
1. Clone this repository and open the `Jamur ESP32` folder in VS Code with the PlatformIO extension.
2. Edit `src/main.cpp` to match your WiFi Credentials:
   ```cpp
   const char *ssid = "YOUR_WIFI_SSID";
   const char *pass = "YOUR_WIFI_PASSWORD";
   ```
3. Update your Firebase Configuration inside `setup()`:
   ```cpp
   config.api_key = "YOUR_FIREBASE_API_KEY";
   config.database_url = "YOUR_FIREBASE_URL";
   ```
4. Build and upload to the ESP32.

## 📡 Serial Protocol (ESP32 <-> Mega)

- **Incoming Data (Mega to ESP32)**:
  `DAT,<CO2>,<Temp>,<Hum>,<Evap>,<BlowerMode>,<BlowerStatus>,<CompMode>,<CompStatus>,<ExhaustMode>,<ExhaustStatus>,<MistMode>,<MistStatus>`
- **Outgoing Setpoints (ESP32 to Mega)**:
  `SET,<TempMin>,<TempMax>,<HumMin>,<HumMax>,<CO2Min>,<CO2Max>,<EvapMin>,<EvapMax>`
- **Command Overrides (Web to ESP32 to Mega)**:
  `CMD,<ActuatorName>,<auto/manual>,<1/0>`
