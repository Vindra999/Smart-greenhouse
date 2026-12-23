#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>
#include <SoftwareSerial.h>
#include <math.h>
#include <stdlib.h>

#include "secrets.h"

constexpr uint8_t LINK_RX_PIN = 14;
constexpr uint8_t LINK_TX_PIN = 12;

constexpr unsigned long WIFI_RETRY_MS = 10000;
constexpr unsigned long SEND_INTERVAL_MS = 3000;
constexpr unsigned long HTTP_TIMEOUT_MS = 8000;

SoftwareSerial link(LINK_RX_PIN, LINK_TX_PIN);

WiFiClient plainClient;
WiFiClientSecure secureClient;

const bool useHttps = strncmp(API_URL, "https", 5) == 0;

String rxLine;
String pendingPayload;

unsigned long lastReconnectMs = 0;
unsigned long lastSendMs = 0;

bool wasConnected = false;

bool parseBool(const String& json, const char* key, bool& out) {
  int pos = json.indexOf(String("\"") + key + "\":");

  if (pos < 0) {
    return false;
  }

  pos += strlen(key) + 3;

  out = json.startsWith("true", pos);

  return out || json.startsWith("false", pos);
}

bool parseNumber(const String& json, const char* key, double& out) {
  int pos = json.indexOf(String("\"") + key + "\":");

  if (pos < 0) {
    return false;
  }

  pos += strlen(key) + 3;

  const char* start = json.c_str() + pos;
  char* end;
  out = strtod(start, &end);

  return end != start && isfinite(out);
}

void forwardControl(const String& response) {
  bool fan, pump;

  if (!parseBool(response, "fan", fan) ||
      !parseBool(response, "pump", pump)) {
    Serial.println("API response is missing device state");
    return;
  }

  double soilAdcDry, soilAdcWet, waterTankHeightCm;
  double tempFanOn, tempFanOff, soilPumpOn, soilPumpOff;
  double cycleMs, serverCmdTimeoutMs;

  if (!parseNumber(response, "SOIL_ADC_DRY", soilAdcDry) ||
      !parseNumber(response, "SOIL_ADC_WET", soilAdcWet) ||
      !parseNumber(response, "WATER_TANK_HEIGHT_CM", waterTankHeightCm) ||
      !parseNumber(response, "TEMP_FAN_ON", tempFanOn) ||
      !parseNumber(response, "TEMP_FAN_OFF", tempFanOff) ||
      !parseNumber(response, "SOIL_PUMP_ON", soilPumpOn) ||
      !parseNumber(response, "SOIL_PUMP_OFF", soilPumpOff) ||
      !parseNumber(response, "CYCLE_MS", cycleMs) ||
      !parseNumber(response, "SERVER_CMD_TIMEOUT_MS", serverCmdTimeoutMs)) {
    Serial.println("API response is missing greenhouse configuration");
    return;
  }

  link.printf(
      "CFG:%.0f,%.0f,%.2f,%.2f,%.2f,%.2f,%.2f,%.0f,%.0f\n",
      soilAdcDry,
      soilAdcWet,
      waterTankHeightCm,
      tempFanOn,
      tempFanOff,
      soilPumpOn,
      soilPumpOff,
      cycleMs,
      serverCmdTimeoutMs
  );
  link.printf("CMD:%d,%d\n", fan, pump);
}

bool sendToApi(const String& body) {
  HTTPClient http;

  bool begun = useHttps
                   ? http.begin(secureClient, API_URL)
                   : http.begin(plainClient, API_URL);

  if (!begun) {
    Serial.println("HTTP begin failed");
    return false;
  }

  http.setTimeout(HTTP_TIMEOUT_MS);

  http.addHeader("Content-Type", "application/json");
  http.addHeader("x-api-key", DEVICE_API_KEY);

  int code = http.POST(body);
  bool ok = code >= 200 && code < 300;

  if (code > 0) {
    Serial.printf("POST -> HTTP %d\n", code);
  } else {
    Serial.printf(
        "POST failed: %s\n",
        http.errorToString(code).c_str()
    );
  }

  if (ok) {
    forwardControl(http.getString());
  }

  http.end();

  return ok;
}

void readFromEsp32() {
  while (link.available()) {
    char c = link.read();

    if (c == '\n') {
      rxLine.trim();

      if (rxLine.startsWith("{")) {
        pendingPayload = rxLine;
        Serial.println("Received: " + pendingPayload);
      }

      rxLine = "";
    } else if (c != '\r') {
      if (rxLine.length() < 300) {
        rxLine += c;
      } else {
        rxLine = "";
      }
    }
  }
}

bool ensureWifi() {
  if (WiFi.status() == WL_CONNECTED) {
    if (!wasConnected) {
      Serial.println(
          "Connected. IP address: " + WiFi.localIP().toString()
      );

      wasConnected = true;
    }

    return true;
  }

  wasConnected = false;

  if (millis() - lastReconnectMs >= WIFI_RETRY_MS) {
    Serial.println("Wi-Fi disconnected; retrying...");

    WiFi.reconnect();
    lastReconnectMs = millis();
  }

  return false;
}

void setup() {
  Serial.begin(9600);
  link.begin(9600);

  secureClient.setInsecure();
  secureClient.setBufferSizes(1024, 512);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.println("Connecting to Wi-Fi...");
}

void loop() {
  readFromEsp32();

  if (!ensureWifi()) {
    return;
  }

  if (pendingPayload.length() > 0 &&
      millis() - lastSendMs >= SEND_INTERVAL_MS) {
    lastSendMs = millis();

    if (sendToApi(pendingPayload)) {
      pendingPayload = "";
    }
  }
}
