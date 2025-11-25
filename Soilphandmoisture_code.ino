#include <Arduino.h>
#include <HardwareSerial.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

// ==================== RS485 / Modbus pH Sensor ====================
#define DE_PIN  5     // Driver Enable
#define RE_PIN  6     // Receiver Enable
#define MOD_RX_PIN 20
#define MOD_TX_PIN 21

HardwareSerial& mod = Serial1;

const byte ph_query[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x01, 0x84, 0x0A};
const int expectedResponseLength = 7;
byte ph_response[expectedResponseLength];

// ==================== Analog Soil Moisture ====================
#define MOISTURE_PIN 0   // Analog input (ADC1_CH0 on C3)

// ==================== BLE Configuration ====================
#define DEVICE_NAME "ESP32C3-SoilSensor"

#define SERVICE_UUID        "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define DATA_CHAR_UUID      "beb5483e-36e1-4688-b7f5-ea07361b26a8"  // Notify: JSON with pH + moisture
#define COMMAND_CHAR_UUID   "beb5483e-36e1-4688-b7f5-ea07361b26aa" // Write: 1=START, 0=STOP

BLEServer* pServer = nullptr;
BLECharacteristic* pDataChar = nullptr;
BLECharacteristic* pCommandChar = nullptr;
BLEAdvertising* pAdvertising = nullptr;

bool deviceConnected = false;
volatile bool isCollectingData = false;

// ==================== Helper: Read pH ====================
float readPH() {
  // Clear buffer
  while (mod.available()) mod.read();

  // Transmit mode
  digitalWrite(DE_PIN, HIGH);
  digitalWrite(RE_PIN, HIGH);
  delay(5);

  mod.write(ph_query, sizeof(ph_query));
  mod.flush();

  // Receive mode
  digitalWrite(DE_PIN, LOW);
  digitalWrite(RE_PIN, LOW);

  unsigned long timeout = millis() + 500;
  while (mod.available() < expectedResponseLength && millis() < timeout) {
    delay(1);
  }

  if (mod.available() >= expectedResponseLength) {
    mod.readBytes(ph_response, expectedResponseLength);

    if (ph_response[0] == 0x01 && ph_response[1] == 0x03 && ph_response[2] == 0x02) {
      uint16_t raw = (ph_response[3] << 8) | ph_response[4];
      return raw / 100.0f;  // Most Chinese pH sensors return value ×100
    }
  }
  return -1.0f;  // Error / timeout
}

// ==================== Helper: Read Moisture ====================
float readMoisturePercent() {
  int raw = analogRead(MOISTURE_PIN);
  // ESP32-C3 ADC is ~12 bit → 0..4095
  // Assuming higher raw = drier (capacitive sensor behavior)
  float percent = 100.0f - (raw * 100.0f / 4095.0f);
  if (percent < 0) percent = 0;
  if (percent > 100) percent = 100;
  return percent;
}

// ==================== Send Combined Data over BLE ====================
void sendSensorData() {
  if (!isCollectingData || !deviceConnected) return;

  float ph = readPH();
  float moisture = readMoisturePercent();

  char json[64];
  if (ph >= 0) {
    snprintf(json, sizeof(json), "{\"ph\":%.2f,\"moisture\":%.2f}", ph, moisture);
  } else {
    snprintf(json, sizeof(json), "{\"ph\":null,\"moisture\":%.2f,\"error\":\"pH timeout\"}", moisture);
  }

  pDataChar->setValue(json);
  pDataChar->notify();

  Serial.printf("Sent → %s\n", json);
}

// ==================== BLE Callbacks ====================
class CommandCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *pCharacteristic) override {
    uint8_t* data = pCharacteristic->getData();
    size_t len = pCharacteristic->getLength();
    if (len == 0) return;

    uint8_t cmd = data[0];
    if (cmd == 1) {
      isCollectingData = true;
      Serial.println("START command → collecting data");
      sendSensorData();  // Immediate first value
    } else if (cmd == 0) {
      isCollectingData = false;
      Serial.println("STOP command → stopped");
    }
  }
};

class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) override {
    deviceConnected = true;
    Serial.println("BLE Central connected");
  }
  void onDisconnect(BLEServer* pServer) override {
    deviceConnected = false;
    isCollectingData = false;
    Serial.println("BLE Central disconnected → restarting advertising");
    delay(500);
    pAdvertising->start();
  }
};

// ==================== Setup ====================
void setup() {
  Serial.begin(115200);
  while (!Serial);

  // --- RS485 ---
  pinMode(DE_PIN, OUTPUT);
  pinMode(RE_PIN, OUTPUT);
  digitalWrite(DE_PIN, LOW);
  digitalWrite(RE_PIN, LOW);
  mod.begin(4800, SERIAL_8N1, MOD_RX_PIN, MOD_TX_PIN);

  // --- BLE ---
  BLEDevice::init(DEVICE_NAME);
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new ServerCallbacks());

  BLEService* pService = pServer->createService(SERVICE_UUID);

  // Data characteristic (notify pH + moisture)
  pDataChar = pService->createCharacteristic(
      DATA_CHAR_UUID,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
  );
  pDataChar->addDescriptor(new BLE2902());
  pDataChar->setValue("{\"ph\":0,\"moisture\":0}");

  // Command characteristic (write 1/0)
  pCommandChar = pService->createCharacteristic(
      COMMAND_CHAR_UUID,
      BLECharacteristic::PROPERTY_WRITE
  );
  pCommandChar->setCallbacks(new CommandCallbacks());

  pService->start();

  pAdvertising = BLEDevice::getAdvertising();
  pAdvertising->addServiceUUID(SERVICE_UUID);
  pAdvertising->setScanResponse(true);
  pAdvertising->setMinPreferred(0x06);
  pAdvertising->setMaxPreferred(0x12);
  pAdvertising->start();

  Serial.println("ESP32-C3 Soil + pH Sensor ready (BLE + RS485)");
  Serial.printf("Name: %s\n", DEVICE_NAME);
}

// ==================== Loop ====================
void loop() {
  if (deviceConnected && isCollectingData) {
    sendSensorData();
    delay(2000);         // Send every 2 seconds (adjust as needed)
  }
  delay(10);
}
