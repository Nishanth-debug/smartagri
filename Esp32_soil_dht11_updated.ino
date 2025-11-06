#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include "DHT.h"

// --- Configuration ---
#define DHTPIN 1
#define DHTTYPE DHT11
#define SENSOR_PIN 0 // Analog pin for soil moisture
#define DEVICE_NAME "ESP32C3-SoilDHT" // Name must match RPi script

// UUIDs (MUST MATCH R-Pi script)
#define SERVICE_UUID      "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define DATA_CHAR_UUID    "beb5483e-36e1-4688-b7f5-ea07361b26a9" // Data read char: M,T,H
#define COMMAND_CHAR_UUID "beb5483e-36e1-4688-b7f5-ea07361b26aa" // R-Pi writes 1 (START) or 0 (STOP)

// Global Variables
BLEServer *pServer = nullptr;
BLECharacteristic *pDataChar = nullptr;
BLECharacteristic *pCommandChar = nullptr;
BLEAdvertising *pAdvertising;
DHT dht(DHTPIN, DHTTYPE);
bool deviceConnected = false;
volatile bool isCollectingData = false; 

// --- Sensor Reading Function ---
void sendData() {
  if (isCollectingData) {
    int rawValue = analogRead(SENSOR_PIN);
    // Note: Calibrate the 4095.0f (full dry) to your sensor's max reading
    float moisturePercent = 100.0f - ((rawValue * 100.0f) / 4095.0f);
    float temperature = dht.readTemperature();
    float humidity = dht.readHumidity();

    if (isnan(temperature) || isnan(humidity)) {
      // Use fallback data if sensor fails
      temperature = 25.0f; 
      humidity = 50.0f;
    }

    char payload[40];
    snprintf(payload, sizeof(payload), "%.2f,%.2f,%.2f",
             moisturePercent, temperature, humidity);

    pDataChar->setValue((uint8_t *)payload, strlen(payload));
    // Important: Use notify() to push data to the connected central device
    pDataChar->notify();
    Serial.printf("📤 Data updated: %s\n", payload);
  }
}

// --- Command Callbacks ---
class CommandCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *pCharacteristic) override {
    // FIX: Using raw data pointer and length to construct std::string.
    // This avoids the compiler's confusion between Arduino's 'String' and C++ 'std::string'.
    uint8_t *data = pCharacteristic->getData();
    size_t len = pCharacteristic->getLength();
    std::string rxValue((char*)data, len);
    
    if (rxValue.length() > 0) {
      // Expecting a single byte: 1 for START, 0 for STOP
      // We read the first byte of the received data
      uint8_t command = (uint8_t)rxValue[0]; 
      
      if (command == 1) { // START
        isCollectingData = true;
        Serial.println(">>> Command: START received. Data collection ON.");
        sendData(); // Set initial value
      } else if (command == 0) { // STOP
        isCollectingData = false;
        Serial.println(">>> Command: STOP received. Data collection OFF.");
      } else {
        Serial.printf(">>> Command: Unknown command received: %d\n", command);
      }
    }
  }
};

// --- Server Callbacks ---
class MyServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *pServer) override {
    deviceConnected = true;
    Serial.println("✅ Central connected");
  }
  void onDisconnect(BLEServer *pServer) override {
    deviceConnected = false;
    isCollectingData = false;
    Serial.println("❌ Central disconnected. Re-enabling advertising.");
    delay(500); 
    pAdvertising->start();
  }
};

// --- Setup ---
void setup() {
  Serial.begin(115200);
  dht.begin();
  delay(100);

  BLEDevice::init(DEVICE_NAME);
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  BLEService *pService = pServer->createService(SERVICE_UUID);

  pDataChar = pService->createCharacteristic(
      DATA_CHAR_UUID, // Using the standard data UUID
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
  );
  pDataChar->addDescriptor(new BLE2902());
  pDataChar->setValue("0.00,0.00,0.00");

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

  Serial.println("✅ BLE advertising started.");
}

// --- Loop ---
void loop() {
  if (deviceConnected && isCollectingData) {
    sendData();
    // Use a short delay here to prevent overwhelming the BLE stack and to control the data rate.
    delay(1000); // Sending data every 1 second when connected and collecting.
  }
  delay(1); 
}
