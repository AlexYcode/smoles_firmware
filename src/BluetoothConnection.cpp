#include <BluetoothConnection.h>
#include "DeviceHardware.h"
#include <ArduinoJson.h>

bool bluetooth_device_connected;
volatile bool recording_active = false;
static BluetoothConnection *activeConnection = nullptr;

namespace {
uint16_t crc16Ccitt(const uint8_t *data, size_t length) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < length; ++i) {
    crc ^= static_cast<uint16_t>(data[i]) << 8;
    for (uint8_t bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021) : static_cast<uint16_t>(crc << 1);
    }
  }
  return crc;
}

bool validId(JsonVariantConst id) {
  return id.is<const char *>() || id.is<int>() || id.is<unsigned long>();
}

void setError(JsonDocument &response, JsonVariantConst id, const char *code, const char *message) {
  response["id"] = id;
  response["ok"] = false;
  response["error"]["code"] = code;
  response["error"]["message"] = message;
}
}

class CharacteristicCallbacks: public BLECharacteristicCallbacks
{
  void onWrite(BLECharacteristic *characteristic)
  {
    std::string rxValue = characteristic->getValue(); 
    if (rxValue.length() > 0)
    {
      if (activeConnection != nullptr) {
        activeConnection->onReceived(rxValue);
      }
    }
  }
};

class ServerCallbacks: public BLEServerCallbacks {
  void onConnect(BLEServer* pServer)
  {
    bluetooth_device_connected = true;
    DeviceHardware::playBluetoothConnectedTone();
  };
 
  void onDisconnect(BLEServer* pServer)
  {
    bluetooth_device_connected = false;
    DeviceHardware::playBluetoothDisconnectedTone();
    pServer->startAdvertising();
  }
};

void BluetoothConnection::setup()
{
  activeConnection = this;
  sequence = 0;
  BLEDevice::init("SMOLEsDevice-0001");

  // https://github.com/nkolban/esp32-snippets/issues/945
  BLEDevice::setMTU(517);

  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ServerCallbacks());

  BLEService *service = server->createService(SERVICE_UUID);
  characteristicTX = service->createCharacteristic(
                      CHARACTERISTIC_UUID_TX,
                      BLECharacteristic::PROPERTY_NOTIFY
                    );

  characteristicTX->addDescriptor(new BLE2902());

  BLECharacteristic *characteristic = service->createCharacteristic(
                                                    CHARACTERISTIC_UUID_RX,
                                                    BLECharacteristic::PROPERTY_WRITE
                                                  );

  characteristic->setCallbacks(new CharacteristicCallbacks());

  service->start();
  server->getAdvertising()->start();
}

void BluetoothConnection::notify(const char *message)
{
  if (bluetooth_device_connected)
  {
    // Serial.println(message);
    characteristicTX->setValue(message);
    characteristicTX->notify();
    // Serial.println("char* message sent");
  }
}

void BluetoothConnection::notify(const std::string &_message)
{
  if (bluetooth_device_connected)
  {
    // Serial.println(_message.c_str());
    characteristicTX->setValue(_message);
    characteristicTX->notify();
    // Serial.println("string message sent");
  }
}

bool BluetoothConnection::isConnected() const {
  return bluetooth_device_connected && characteristicTX != nullptr;
}

void BluetoothConnection::notifyJson(const char *json) {
  notify(json);
}

void BluetoothConnection::onReceived(const std::string &value) {
  rxBuffer += value;
  size_t newline;
  while ((newline = rxBuffer.find('\n')) != std::string::npos) {
    std::string line = rxBuffer.substr(0, newline);
    rxBuffer.erase(0, newline + 1);
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (!line.empty()) {
      handleCommand(line);
    }
  }
  if (rxBuffer.size() > 512) {
    rxBuffer.clear();
    notifyJson("{\"ok\":false,\"error\":{\"code\":\"line_too_long\",\"message\":\"Command exceeds 512 bytes\"}}\n");
  }
}

void BluetoothConnection::handleCommand(const std::string &line) {
  JsonDocument command;
  DeserializationError parseError = deserializeJson(command, line);
  JsonDocument response;
  JsonVariantConst id = command["id"];
  response["id"] = id;
  if (parseError || !command["cmd"].is<const char *>() || !validId(id)) {
    setError(response, id, "invalid_command", "Expected JSON with id and cmd");
    std::string output;
    serializeJson(response, output);
    output += '\n';
    notifyJson(output.c_str());
    return;
  }

  const char *cmd = command["cmd"];
  bool success = true;
  const char *errorCode = nullptr;
  const char *errorMessage = nullptr;
  if (strcmp(cmd, "start_recording") == 0) {
    recording_active = true;
    sequence = 0;
    DeviceHardware::setRecording(true);
  } else if (strcmp(cmd, "stop_recording") == 0) {
    recording_active = false;
    DeviceHardware::setRecording(false);
  } else if (strcmp(cmd, "get_status") == 0) {
    response["status"]["recording"] = recording_active;
    response["status"]["connected"] = bluetooth_device_connected;
    response["status"]["imu_available"] = DeviceHardware::mpu6050Available();
    response["status"]["rtc_available"] = DeviceHardware::ds3231Available();
  } else if (strcmp(cmd, "get_time") == 0) {
    DeviceHardware::Ds3231DateTime dateTime;
    if (!DeviceHardware::readDs3231(dateTime)) {
      success = false;
      errorCode = "rtc_unavailable";
      errorMessage = "DS3231 is not available";
    } else {
      response["unix_ms"] = DeviceHardware::dateTimeToUnixMs(dateTime);
    }
  } else if (strcmp(cmd, "set_time") == 0 || strcmp(cmd, "sync_time") == 0) {
    uint64_t unixMs = command["unix_ms"] | command["phone_unix_ms"] | 0ULL;
    if (unixMs < 946684800000ULL || unixMs > 4102444800000ULL || !DeviceHardware::writeDs3231UnixMs(unixMs)) {
      success = false;
      errorCode = "invalid_time";
      errorMessage = "unix_ms must be a valid UTC time from 2000 through 2100";
    }
  } else if (strcmp(cmd, "set_led") == 0) {
    const char *color = command["color"] | "";
    const char *mode = command["mode"] | "";
    DeviceHardware::LedOverrideColor ledColor = DeviceHardware::LedOverrideColor::None;
    if (strcmp(color, "green") == 0) ledColor = DeviceHardware::LedOverrideColor::Green;
    else if (strcmp(color, "blue") == 0) ledColor = DeviceHardware::LedOverrideColor::Blue;
    else if (strcmp(color, "red") == 0) ledColor = DeviceHardware::LedOverrideColor::Red;
    else if (strcmp(color, "all") == 0) ledColor = DeviceHardware::LedOverrideColor::All;
    else { success = false; errorCode = "invalid_led_color"; errorMessage = "color must be green, blue, red, or all"; }
    DeviceHardware::LedOverrideMode ledMode = DeviceHardware::LedOverrideMode::Off;
    if (success && strcmp(mode, "on") == 0) ledMode = DeviceHardware::LedOverrideMode::On;
    else if (success && strcmp(mode, "blink") == 0) ledMode = DeviceHardware::LedOverrideMode::Blink;
    else if (success && strcmp(mode, "off") != 0) { success = false; errorCode = "invalid_led_mode"; errorMessage = "mode must be off, on, or blink"; }
    uint32_t period = command["period_ms"] | 500U;
    if (success && (period < 50 || period > 10000)) { success = false; errorCode = "invalid_period"; errorMessage = "period_ms must be 50..10000"; }
    if (success) {
      if (ledMode == DeviceHardware::LedOverrideMode::Off) DeviceHardware::clearLedOverride();
      else DeviceHardware::setLedOverride(ledColor, ledMode, period);
    }
  } else if (strcmp(cmd, "buzzer") == 0) {
    uint16_t low = command["low_hz"] | 0U;
    uint16_t high = command["high_hz"] | 0U;
    uint16_t duration = command["duration_ms"] | 0U;
    if (low > 10000 || high > 10000 || duration == 0 || duration > 5000 || (low == 0 && high == 0)) {
      success = false; errorCode = "invalid_buzzer"; errorMessage = "frequencies must be 0..10000, one nonzero, duration 1..5000";
    } else {
      DeviceHardware::playCommandTone(low, high, duration);
    }
  } else {
    success = false;
    errorCode = "unknown_command";
    errorMessage = "Unsupported cmd";
  }

  if (success) {
    response["ok"] = true;
    if (!response["status"] && strcmp(cmd, "get_status") == 0) response["status"]["recording"] = recording_active;
  } else {
    setError(response, id, errorCode, errorMessage);
  }
  std::string output;
  serializeJson(response, output);
  output += '\n';
  notifyJson(output.c_str());
}

void BluetoothConnection::notifyData(const int16_t *pressure, const DataFrame &frameWithoutCrc) {
  if (!isConnected()) return;
  DataFrame frame = frameWithoutCrc;
  frame.magic = DATA_FRAME_MAGIC;
  frame.version = DATA_FRAME_VERSION;
  frame.type = DATA_FRAME_TYPE;
  frame.sequence = sequence++;
  for (uint8_t i = 0; i < NUMBER_OF_PRESSURE_SENSORS; ++i) frame.pressure[i] = pressure[i];
  frame.crc16 = crc16Ccitt(reinterpret_cast<const uint8_t *>(&frame), DATA_FRAME_SIZE - sizeof(frame.crc16));

  const uint8_t *bytes = reinterpret_cast<const uint8_t *>(&frame);
  const uint16_t chunkCount = (DATA_FRAME_SIZE + DATA_CHUNK_PAYLOAD_SIZE - 1) / DATA_CHUNK_PAYLOAD_SIZE;
  for (uint16_t chunk = 0; chunk < chunkCount; ++chunk) {
    uint8_t packet[DATA_CHUNK_HEADER_SIZE + DATA_CHUNK_PAYLOAD_SIZE] = {};
    packet[0] = DATA_CHUNK_MAGIC & 0xFF;
    packet[1] = DATA_CHUNK_MAGIC >> 8;
    packet[2] = DATA_CHUNK_VERSION;
    packet[3] = DATA_CHUNK_TYPE;
    memcpy(packet + 4, &frame.sequence, sizeof(frame.sequence));
    packet[8] = chunk & 0xFF;
    packet[9] = chunk >> 8;
    packet[10] = chunkCount & 0xFF;
    packet[11] = chunkCount >> 8;
    uint16_t offset = chunk * DATA_CHUNK_PAYLOAD_SIZE;
    uint16_t count = DATA_FRAME_SIZE - offset;
    if (count > DATA_CHUNK_PAYLOAD_SIZE) count = DATA_CHUNK_PAYLOAD_SIZE;
    memcpy(packet + DATA_CHUNK_HEADER_SIZE, bytes + offset, count);
    characteristicTX->setValue(packet, DATA_CHUNK_HEADER_SIZE + count);
    characteristicTX->notify();
  }
}