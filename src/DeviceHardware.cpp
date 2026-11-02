#include "DeviceHardware.h"

#include <Wire.h>

namespace {
constexpr uint8_t BLUE_LED_PIN = 32;
constexpr uint8_t GREEN_LED_PIN = 17;
constexpr uint8_t RED_LED_PIN = 16;
constexpr uint8_t BUZZER_LOW_PIN = 25;
constexpr uint8_t BUZZER_HIGH_PIN = 26;
constexpr int SDA_PIN = 21;
constexpr int SCL_PIN = 22;
constexpr uint8_t MPU6050_ADDRESS = 0x69;
constexpr uint8_t DS3231_ADDRESS = 0x68;

bool mpuAvailable = false;
bool rtcAvailable = false;
bool warningPrinted = false;

uint8_t fromBcd(uint8_t value) {
  return ((value >> 4) * 10) + (value & 0x0F);
}

void setLed(uint8_t pin, bool on) {
  if (pin == GREEN_LED_PIN || pin == RED_LED_PIN) {
    return;
  }
  digitalWrite(pin, on ? HIGH : LOW);
}

bool writeRegister(uint8_t address, uint8_t reg, uint8_t value) {
  Wire.beginTransmission(address);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

bool readRegisters(uint8_t address, uint8_t reg, uint8_t *buffer, size_t length) {
  Wire.beginTransmission(address);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) {
    return false;
  }
  if (Wire.requestFrom(static_cast<int>(address), static_cast<int>(length)) != length) {
    return false;
  }
  for (size_t i = 0; i < length; ++i) {
    buffer[i] = Wire.read();
  }
  return true;
}

void playTonePair(unsigned int lowFrequency, unsigned int highFrequency,
                  unsigned long duration) {
  tone(BUZZER_LOW_PIN, lowFrequency, duration);
  tone(BUZZER_HIGH_PIN, highFrequency, duration);
  delay(duration);
  noTone(BUZZER_LOW_PIN);
  noTone(BUZZER_HIGH_PIN);
}
}

namespace DeviceHardware {

void begin() {
  pinMode(BLUE_LED_PIN, OUTPUT);
  pinMode(GREEN_LED_PIN, INPUT);
  pinMode(RED_LED_PIN, INPUT);
  pinMode(BUZZER_LOW_PIN, OUTPUT);
  pinMode(BUZZER_HIGH_PIN, OUTPUT);
  setLed(BLUE_LED_PIN, false);

  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(400000);

  uint8_t whoAmI = 0;
  mpuAvailable = readRegisters(MPU6050_ADDRESS, 0x75, &whoAmI, 1) &&
                 (whoAmI == 0x68 || whoAmI == 0x69);
  if (mpuAvailable) {
    mpuAvailable = writeRegister(MPU6050_ADDRESS, 0x6B, 0x00);
  }

  uint8_t seconds = 0;
  rtcAvailable = readRegisters(DS3231_ADDRESS, 0x00, &seconds, 1);

  if (!mpuAvailable) {
    Serial.println("MPU-6050 not found at 0x69; set AD0 HIGH");
  }
  if (!rtcAvailable) {
    Serial.println("DS3231 not found at 0x68");
  }
  if (!warningPrinted && (GREEN_LED_PIN >= 34 || RED_LED_PIN >= 34)) {
    Serial.println("Warning: GPIO34/GPIO35 are input-only on classic ESP32");
    warningPrinted = true;
  }
}

void updateStatus(bool bluetoothConnected, bool recording) {
  static unsigned long lastChange = 0;
  static bool phase = false;
  unsigned long now = millis();
  unsigned long interval = bluetoothConnected ? 500 : 250;
  if (now - lastChange >= interval) {
    lastChange = now;
    phase = !phase;
  }

  if (!bluetoothConnected) {
    setLed(GREEN_LED_PIN, phase);
    setLed(BLUE_LED_PIN, phase);
    setLed(RED_LED_PIN, false);
    return;
  }

  if (recording) {
    setLed(GREEN_LED_PIN, false);
    setLed(BLUE_LED_PIN, phase);
    setLed(RED_LED_PIN, !phase);
    return;
  }

  setLed(GREEN_LED_PIN, !phase);
  setLed(BLUE_LED_PIN, phase);
  setLed(RED_LED_PIN, false);
}

void setRecording(bool recording) {
  (void)recording;
}

void playBluetoothConnectedTone() {
  playTonePair(50, 1000, 250);
}

void playBluetoothDisconnectedTone() {
  playTonePair(1000, 50, 250);
}

bool mpu6050Available() {
  return mpuAvailable;
}

bool readMpu6050(Mpu6050Sample &sample) {
  uint8_t buffer[14];
  if (!mpuAvailable || !readRegisters(MPU6050_ADDRESS, 0x3B, buffer, sizeof(buffer))) {
    return false;
  }
  sample.accelerationX = (static_cast<int16_t>(buffer[0]) << 8) | buffer[1];
  sample.accelerationY = (static_cast<int16_t>(buffer[2]) << 8) | buffer[3];
  sample.accelerationZ = (static_cast<int16_t>(buffer[4]) << 8) | buffer[5];
  sample.temperature = (static_cast<int16_t>(buffer[6]) << 8) | buffer[7];
  sample.rotationX = (static_cast<int16_t>(buffer[8]) << 8) | buffer[9];
  sample.rotationY = (static_cast<int16_t>(buffer[10]) << 8) | buffer[11];
  sample.rotationZ = (static_cast<int16_t>(buffer[12]) << 8) | buffer[13];
  return true;
}

bool ds3231Available() {
  return rtcAvailable;
}

bool readDs3231(Ds3231DateTime &dateTime) {
  uint8_t buffer[7];
  if (!rtcAvailable || !readRegisters(DS3231_ADDRESS, 0x00, buffer, sizeof(buffer))) {
    return false;
  }
  dateTime.second = fromBcd(buffer[0] & 0x7F);
  dateTime.minute = fromBcd(buffer[1] & 0x7F);
  dateTime.hour = fromBcd(buffer[2] & 0x3F);
  dateTime.day = fromBcd(buffer[3] & 0x07);
  dateTime.date = fromBcd(buffer[4] & 0x3F);
  dateTime.month = fromBcd(buffer[5] & 0x1F);
  dateTime.year = 2000 + fromBcd(buffer[6]);
  return true;
}

}