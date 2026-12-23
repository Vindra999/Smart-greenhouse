#include <Arduino.h>
#include <DHT.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>

constexpr uint8_t DHT_PIN = 18;
constexpr uint8_t SOIL_PIN = 34;
constexpr uint8_t FAN_RELAY_PIN = 26;
constexpr uint8_t PUMP_RELAY_PIN = 27;
constexpr uint8_t TRIG_PIN = 25;
constexpr uint8_t ECHO_PIN = 33;
constexpr uint8_t LINK_RX_PIN = 16;
constexpr uint8_t LINK_TX_PIN = 17;

constexpr uint8_t RELAY_ON = LOW;
constexpr uint8_t RELAY_OFF = HIGH;

struct Configuration {
  int soilAdcDry = 2400;
  int soilAdcWet = 600;
  float waterTankHeightCm = 8.8f;
  float tempFanOn = 29.0f;
  float tempFanOff = 28.0f;
  float soilPumpOn = 20.0f;
  float soilPumpOff = 25.0f;
  unsigned long cycleMs = 2000;
  unsigned long serverCmdTimeoutMs = 15000;
};

Configuration config;

struct Reading {
  float temperature;
  float humidity;
  float soil;
  int soilAdc;
  float waterLevel;
};

DHT dht(DHT_PIN, DHT22);
Adafruit_SH1106G display(128, 64, &Wire, -1);

bool displayReady = false;

String linkLine;
unsigned long lastServerCmdMs = 0;

void setRelay(uint8_t pin, bool on) {
  digitalWrite(pin, on ? RELAY_ON : RELAY_OFF);
}

bool relayIsOn(uint8_t pin) {
  return digitalRead(pin) == RELAY_ON;
}

void handleCommand(const char* line) {
  if (strncmp(line, "CFG:", 4) == 0) {
    int soilAdcDry, soilAdcWet;
    float waterTankHeightCm, tempFanOn, tempFanOff, soilPumpOn, soilPumpOff;
    unsigned long cycleMs, serverCmdTimeoutMs;

    if (sscanf(
            line,
            "CFG:%d,%d,%f,%f,%f,%f,%f,%lu,%lu",
            &soilAdcDry,
            &soilAdcWet,
            &waterTankHeightCm,
            &tempFanOn,
            &tempFanOff,
            &soilPumpOn,
            &soilPumpOff,
            &cycleMs,
            &serverCmdTimeoutMs
        ) != 9 ||
        soilAdcWet < 0 ||
        soilAdcDry > 4095 ||
        soilAdcDry <= soilAdcWet ||
        waterTankHeightCm <= 0 ||
        tempFanOff >= tempFanOn ||
        soilPumpOn < 0 ||
        soilPumpOff > 100 ||
        soilPumpOn >= soilPumpOff ||
        cycleMs == 0 ||
        cycleMs > 2147483647UL ||
        serverCmdTimeoutMs == 0 ||
        serverCmdTimeoutMs > 2147483647UL) {
      Serial.println("Invalid greenhouse configuration received");
      return;
    }

    config.soilAdcDry = soilAdcDry;
    config.soilAdcWet = soilAdcWet;
    config.waterTankHeightCm = waterTankHeightCm;
    config.tempFanOn = tempFanOn;
    config.tempFanOff = tempFanOff;
    config.soilPumpOn = soilPumpOn;
    config.soilPumpOff = soilPumpOff;
    config.cycleMs = cycleMs;
    config.serverCmdTimeoutMs = serverCmdTimeoutMs;
    return;
  }

  int fan, pump;

  if (sscanf(line, "CMD:%d,%d", &fan, &pump) != 2) {
    return;
  }

  setRelay(FAN_RELAY_PIN, fan);
  setRelay(PUMP_RELAY_PIN, pump);

  lastServerCmdMs = millis();
}

void pollLink() {
  while (Serial2.available()) {
    char c = Serial2.read();

    if (c == '\n') {
      linkLine.trim();
      handleCommand(linkLine.c_str());
      linkLine = "";
    } else if (c != '\r') {
      if (linkLine.length() < 160) {
        linkLine += c;
      } else {
        linkLine = "";
      }
    }
  }
}

float readWaterLevelCm() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);

  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  long duration = pulseIn(ECHO_PIN, HIGH, 30000);

  if (duration == 0) {
    return NAN;
  }

  float distanceCm = duration * 0.0343f / 2.0f;

  return constrain(
      config.waterTankHeightCm - distanceCm,
      0.0f,
      config.waterTankHeightCm
  );
}

Reading readSensors() {
  Reading r;

  r.temperature = dht.readTemperature();
  r.humidity = dht.readHumidity();
  r.soilAdc = analogRead(SOIL_PIN);

  r.soil = constrain(
      (float)(config.soilAdcDry - r.soilAdc) /
          (config.soilAdcDry - config.soilAdcWet) * 100.0f,
      0.0f,
      100.0f
  );

  r.waterLevel = readWaterLevelCm();

  return r;
}

void runLocalControl(const Reading& r) {
  if (!isnan(r.temperature)) {
    if (r.temperature >= config.tempFanOn) {
      setRelay(FAN_RELAY_PIN, true);
    } else if (r.temperature <= config.tempFanOff) {
      setRelay(FAN_RELAY_PIN, false);
    }
  }

  if (r.soil <= config.soilPumpOn) {
    setRelay(PUMP_RELAY_PIN, true);
  } else if (r.soil >= config.soilPumpOff) {
    setRelay(PUMP_RELAY_PIN, false);
  }
}

void printValue(float v, int decimals, const char* unit) {
  if (isnan(v)) {
    display.print("--");
  } else {
    display.print(v, decimals);
  }

  display.println(unit);
}

void drawDisplay(const Reading& r, bool fanOn, bool pumpOn) {
  if (!displayReady) {
    return;
  }

  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SH110X_WHITE);

  display.setCursor(0, 0);
  display.println("SMART GREENHOUSE");

  display.setCursor(0, 14);

  display.print("Temp: ");
  printValue(r.temperature, 1, " C");

  display.print("Air: ");
  printValue(r.humidity, 0, " %");

  display.print("Soil: ");
  printValue(r.soil, 0, " %");

  display.print("Water: ");
  printValue(r.waterLevel, 1, " cm");

  display.printf(
      "Fan: %s  Pump: %s\n",
      fanOn ? "ON" : "OFF",
      pumpOn ? "ON" : "OFF"
  );

  display.display();
}

void formatJsonNumber(char* buf, size_t size, float v, int decimals) {
  if (isnan(v)) {
    strlcpy(buf, "null", size);
  } else {
    snprintf(buf, size, "%.*f", decimals, v);
  }
}

void sendTelemetry(const Reading& r, bool fanOn, bool pumpOn) {
  char temp[12];
  char hum[12];
  char soil[12];
  char water[12];
  char payload[160];

  formatJsonNumber(temp, sizeof(temp), r.temperature, 1);
  formatJsonNumber(hum, sizeof(hum), r.humidity, 1);
  formatJsonNumber(soil, sizeof(soil), r.soil, 2);
  formatJsonNumber(water, sizeof(water), r.waterLevel, 1);

  snprintf(
      payload,
      sizeof(payload),
      "{\"temperature\":%s,\"air_humidity\":%s,"
      "\"soil_moisture\":%s,\"soil_adc\":%d,"
      "\"water_level_cm\":%s}",
      temp,
      hum,
      soil,
      r.soilAdc,
      water
  );

  Serial2.println(payload);

  Serial.printf(
      "%s | fan=%d pump=%d\n",
      payload,
      fanOn,
      pumpOn
  );
}

void setup() {
  Serial.begin(115200);
  Serial2.begin(9600, SERIAL_8N1, LINK_RX_PIN, LINK_TX_PIN);

  digitalWrite(FAN_RELAY_PIN, RELAY_OFF);
  digitalWrite(PUMP_RELAY_PIN, RELAY_OFF);

  pinMode(FAN_RELAY_PIN, OUTPUT);
  pinMode(PUMP_RELAY_PIN, OUTPUT);

  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  digitalWrite(TRIG_PIN, LOW);

  dht.begin();
  analogReadResolution(12);
  Wire.begin(21, 22);

  displayReady = display.begin(0x3C, true);

  if (!displayReady) {
    Serial.println("OLED initialization failed!");
  }
}

void loop() {
  pollLink();

  static unsigned long nextCycleMs = 0;

  if ((long)(millis() - nextCycleMs) < 0) {
    return;
  }

  nextCycleMs = millis() + config.cycleMs;

  Reading r = readSensors();

  bool serverActive =
      lastServerCmdMs != 0 &&
      millis() - lastServerCmdMs < config.serverCmdTimeoutMs;

  if (!serverActive) {
    runLocalControl(r);
  }

  bool fanOn = relayIsOn(FAN_RELAY_PIN);
  bool pumpOn = relayIsOn(PUMP_RELAY_PIN);

  drawDisplay(r, fanOn, pumpOn);
  sendTelemetry(r, fanOn, pumpOn);
}
