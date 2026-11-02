#ifndef SMOLES_DEVICE_HARDWARE_H
#define SMOLES_DEVICE_HARDWARE_H

#include <Arduino.h>

namespace DeviceHardware {

struct Mpu6050Sample {
  int16_t accelerationX;
  int16_t accelerationY;
  int16_t accelerationZ;
  int16_t temperature;
  int16_t rotationX;
  int16_t rotationY;
  int16_t rotationZ;
};

struct Ds3231DateTime {
  uint8_t second;
  uint8_t minute;
  uint8_t hour;
  uint8_t day;
  uint8_t date;
  uint8_t month;
  uint16_t year;
};

void begin();
void updateStatus(bool bluetoothConnected, bool recording);
void setRecording(bool recording);
void playBluetoothConnectedTone();
void playBluetoothDisconnectedTone();

bool mpu6050Available();
bool readMpu6050(Mpu6050Sample &sample);
bool ds3231Available();
bool readDs3231(Ds3231DateTime &dateTime);

}

#endif