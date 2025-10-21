#include <WiFi.h>
#include <Wire.h>
#include "HX711.h"
#include <HTTPClient.h>
#include <TinyGPS++.h>
#include <HardwareSerial.h>

// WiFi Credentials
const char* ssid = "ZTE_2.4G_3JyGtw";
const char* password = "4y7JrrGH";

// Firebase Settings
const String firebaseHost1 = "https://smart-9a198-default-rtdb.asia-southeast1.firebasedatabase.app";
const String firebaseHost2 = "https://smartbin-75fc3-default-rtdb.asia-southeast1.firebasedatabase.app";
const String firebasePath = "/monitoring/data.json";

// HX711 Load Cell
#define DT1 33
#define SCK1 32
HX711 scale;

// Ultrasonic Sensor
#define TRIG_PIN 5
#define ECHO_PIN 4

// Buzzer and LEDs
#define BUZZER 21
#define GREEN_LED 18
#define RED_LED 19

// GPS
TinyGPSPlus gps;
HardwareSerial gpsSerial(1); // UART1
#define GPS_RX 16  // GPS TX → ESP32 RX
#define GPS_TX 17  // GPS RX → ESP32 TX

// Calibration and Thresholds
const float calibration_factor = -309000;
const float maxWeight = 1.0;
const int minDistance = 5;
const int maxDistance = 30;
const int alertThreshold = 85;
const long interval = 1000;

unsigned long previousMillis = 0;
unsigned long lastGPSFixTime = 0;
bool buzzerTriggered = false;

void setup() {
  Serial.begin(115200);
  gpsSerial.begin(9600, SERIAL_8N1, GPS_RX, GPS_TX);

  scale.begin(DT1, SCK1);
  scale.set_scale(calibration_factor);
  scale.tare();

  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  pinMode(BUZZER, OUTPUT);
  pinMode(GREEN_LED, OUTPUT);
  pinMode(RED_LED, OUTPUT);

  digitalWrite(BUZZER, LOW);
  digitalWrite(GREEN_LED, LOW);
  digitalWrite(RED_LED, LOW);

  WiFi.setSleep(false); // improve stability
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi Connected");
}

float getStableWeight() {
  if (!scale.is_ready()) return 0;
  float sum = 0;
  for (int i = 0; i < 5; i++) {
    sum += scale.get_units(1);
    delay(5);
  }
  return max(0.0f, sum / 5.0f);
}

int getDistance() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  int duration = pulseIn(ECHO_PIN, HIGH, 30000);
  if (duration == 0 || duration >= 30000) return -1;
  return duration * 0.034 / 2;
}

int getHeightPercent(int distance) {
  if (distance == -1) return -1;
  if (distance <= minDistance) return 100;
  if (distance >= maxDistance) return 0;
  return map(distance, maxDistance, minDistance, 0, 100);
}

void alertBuzzer() {
  digitalWrite(BUZZER, HIGH);
  delay(300);
  digitalWrite(BUZZER, LOW);
  delay(300);
}

void blinkRedError() {
  digitalWrite(RED_LED, HIGH);
  delay(100);
  digitalWrite(RED_LED, LOW);
  delay(100);
}

void uploadToFirebase(float weight, int weightPercent, int distance, int heightPercent, float binLevel, double lat, double lng) {
  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    String payload = "{";
    payload += "\"weight_kg\":" + String(weight, 3) + ",";
    payload += "\"weight_percent\":" + String((int)weightPercent) + ",";
    payload += "\"distance_cm\":" + String(distance) + ",";
    payload += "\"height_percent\":" + String((int)heightPercent) + ",";
    payload += "\"bin_level\":" + String((int)binLevel) + ",";
    payload += "\"latitude\":" + String(lat, 6) + ",";
    payload += "\"longitude\":" + String(lng, 6);
    payload += "}";

    http.begin(firebaseHost1 + firebasePath);
    http.addHeader("Content-Type", "application/json");
    int httpCode1 = http.PUT(payload);
    Serial.print("Firebase 1 Response: ");
    Serial.println(httpCode1);
    http.end();

    http.begin(firebaseHost2 + firebasePath);
    http.addHeader("Content-Type", "application/json");
    int httpCode2 = http.PUT(payload);
    Serial.print("Firebase 2 Response: ");
    Serial.println(httpCode2);
    http.end();
  }
}

void loop() {
  // Read GPS
  while (gpsSerial.available()) {
    char c = gpsSerial.read();
    gps.encode(c);
    // Serial.write(c);  // Optional: view NMEA data
  }

  if (gps.location.isValid()) {
    lastGPSFixTime = millis();
  } else if (millis() - lastGPSFixTime > 10000) {
    Serial.println("WARNING: GPS fix timeout. Location may be invalid.");
  }

  unsigned long currentMillis = millis();
  if (currentMillis - previousMillis >= interval) {
    previousMillis = currentMillis;

    float weight = getStableWeight();
    float weightPercent = min((weight / maxWeight) * 100.0, 100.0);

    int distance = getDistance();
    int heightPercent = getHeightPercent(distance);

    float binLevel;
    if (heightPercent == -1 && weightPercent == 0) {
      binLevel = 0;
      blinkRedError(); // Both sensors failed
    } else if (heightPercent == -1) {
      binLevel = weightPercent;
    } else {
      binLevel = (weightPercent + heightPercent) / 2.0;
    }

    binLevel = constrain(binLevel, 0.0f, 100.0f);

    double latitude = 0.0;
    double longitude = 0.0;
    if (gps.location.isValid() && gps.location.age() < 2000) {
      latitude = gps.location.lat();
      longitude = gps.location.lng();
    }

    int satellites = gps.satellites.value();

    // Debug Output
    Serial.println("===== BIN 1 DATA =====");
    Serial.printf("Weight: %.2f kg (%.0f%%)\n", weight, weightPercent);
    Serial.printf("Distance: %d cm (Height %%: %d%%)\n", distance, heightPercent);
    Serial.printf("Bin Level: %.0f%%\n", binLevel);
    Serial.printf("GPS: Lat %.6f, Lon %.6f\n", latitude, longitude);
    Serial.printf("Satellites: %d\n", satellites);
    Serial.println("======================\n");

    // LED logic
    if (heightPercent == -1) {
      blinkRedError(); // Sensor error blinking
    } else {
      if (binLevel >= 90) {
        digitalWrite(RED_LED, HIGH);
        digitalWrite(GREEN_LED, LOW);
      } else {
        digitalWrite(RED_LED, LOW);
        digitalWrite(GREEN_LED, HIGH);
      }
    }

    // Buzzer logic
    if (binLevel >= alertThreshold && !buzzerTriggered) {
      alertBuzzer();
      buzzerTriggered = true;
    } else if (binLevel < alertThreshold) {
      buzzerTriggered = false;
    }

    // Reconnect WiFi if dropped
    static unsigned long lastReconnectAttempt = 0;
    if (WiFi.status() != WL_CONNECTED) {
      if (millis() - lastReconnectAttempt > 5000) {
        Serial.println("Reconnecting to WiFi...");
        WiFi.disconnect();
        WiFi.begin(ssid, password);
        lastReconnectAttempt = millis();
      }
    }

    // Firebase upload
    uploadToFirebase(weight, weightPercent, distance, heightPercent, binLevel, latitude, longitude);
  }

  // Manual tare via serial input
  if (Serial.available()) {
    if (Serial.read() == 't') {
      scale.tare();
      Serial.println("Tare set!");
    }
  }
}
