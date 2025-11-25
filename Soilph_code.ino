// This code is designed for ESP32-C3 SuperMini, using HardwareSerial (Serial1)
// for RS485 Modbus communication with a PH sensor.

#include <HardwareSerial.h>

// --- Pin Definitions (User Requested) ---
#define DE_PIN 5 // Driver Enable pin (from user request)
#define RE_PIN 6 // Receiver Enable pin (from user request)

// --- Modbus Serial Pin Configuration ---
// Using GPIO 20 (RX) and GPIO 21 (TX) for Serial1.
// These are standard, non-conflicting pins on the ESP32-C3.
#define MOD_RX_PIN 20
#define MOD_TX_PIN 21

// Modbus RTU Command to Read PH Value (1 register)
// 0x01: Slave ID (1)
// 0x03: Function Code (Read Holding Registers)
// 0x00 0x00: Starting Register Address
// 0x00 0x01: Number of Registers to Read (1)
// 0x84 0x0A: CRC16 Checksum
const byte ph_query[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x01, 0x84, 0x0A};

// Buffer to hold the 7-byte response: ID, FC, ByteCount, DataHigh, DataLow, CRCLow, CRCHigh
const int expectedResponseLength = 7;
byte values[expectedResponseLength];

// Alias Serial1 to 'mod' for the Modbus connection
HardwareSerial& mod = Serial1;

void setup()
{
  // Initialize the main Serial port for debugging and logging
  Serial.begin(115200);
  while (!Serial); // Wait for the console to be ready

  // Initialize HardwareSerial for Modbus, specifying baud rate, pins, and config
  mod.begin(4800, SERIAL_8N1, MOD_RX_PIN, MOD_TX_PIN);

  // Configure RS485 control pins
  pinMode(RE_PIN, OUTPUT);
  pinMode(DE_PIN, OUTPUT);

  // Set default state: Receiver Enabled (LOW), Driver Disabled (LOW)
  // Note: For many transceivers, both LOW enables reception.
  digitalWrite(DE_PIN, LOW);
  digitalWrite(RE_PIN, LOW);

  Serial.println("\n--- PH Meter Modbus Reader Initialized (ESP32-C3) ---");
  Serial.printf("RS485 Control: DE=GPIO%d, RE=GPIO%d\n", DE_PIN, RE_PIN);
  Serial.printf("Modbus Serial: RX=GPIO%d, TX=GPIO%d @ 4800 baud\n", MOD_RX_PIN, MOD_TX_PIN);
}

void loop()
{
  // 1. Clear any junk data from the receive buffer before sending a new command
  while(mod.available()) {
    mod.read();
  }

  // 2. Set RS485 module to Transmit mode
  // Assuming DE/RE are active HIGH for transmit based on common modules and your original code's high/high sequence
  digitalWrite(DE_PIN, HIGH);
  digitalWrite(RE_PIN, HIGH);
  delay(5); // Give the transceiver a moment to switch modes

  // 3. Send the Modbus request
  if (mod.write(ph_query, sizeof(ph_query)) == sizeof(ph_query))
  {
    mod.flush(); // Wait for the transmission to fully complete

    // 4. Switch back to Receive mode
    digitalWrite(DE_PIN, LOW);
    digitalWrite(RE_PIN, LOW);
    
    // 5. Read the response with a timeout
    unsigned long startTime = millis();
    const unsigned long timeout = 500; // 500ms timeout for response

    Serial.print("\nSending query... Waiting for 7-byte response: ");

    // Wait until timeout or enough bytes are available
    while (mod.available() < expectedResponseLength && (millis() - startTime < timeout)) {
      delay(1);
    }

    if (mod.available() >= expectedResponseLength) {
        int bytesRead = mod.readBytes(values, expectedResponseLength);
        Serial.printf("%d bytes received: ", bytesRead);

        // Print raw hexadecimal values
        for (int i = 0; i < bytesRead; i++) {
          Serial.printf("%02X ", values[i]);
        }
        Serial.println();

        // Check for valid Modbus RTU response (SlaveID=0x01, FuncCode=0x03, ByteCount=0x02)
        if (bytesRead >= expectedResponseLength && values[0] == 0x01 && values[1] == 0x03 && values[2] == 0x02) {
            
            // Extract the 16-bit integer value from the response (Index 3 is High Byte, Index 4 is Low Byte)
            uint16_t rawValue = (values[3] << 8) | values[4];

            // Standard Modbus PH sensors often scale the value by 100 (e.g., 7.00 = 700)
            float soil_ph = (float)rawValue / 100.0;

            Serial.print("16-bit Raw Value: ");
            Serial.println(rawValue);
            Serial.print("--- Calculated Soil PH: ");
            Serial.println(soil_ph, 2); // Print with 2 decimal places

        } else {
            Serial.println("Error: Modbus response malformed (ID, FC, or Byte Count mismatch).");
        }
    } else {
        Serial.println("Error: Timeout or not enough bytes received.");
    }
  } else {
    Serial.println("Error: Failed to send Modbus query.");
  }

  delay(3000); // Wait 3 seconds before the next reading
}
