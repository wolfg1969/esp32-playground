/*
 * ESP32 PMS5003 Laser Dust Sensor Test
 *
 * PMS5003 Pinout:
 * 1. VCC  -> 5V (can also use 3.3V for ESP32, but 5V gives better laser performance)
 * 2. GND  -> GND
 * 3. TX   -> GPIO16 (RX2) of ESP32
 * 4. RX   -> GPIO17 (TX2) of ESP32
 * 5. RESET-> Optional, can connect to GPIO pin for software reset
 * 6. SET  -> Optional, usually left floating or pulled high
 *
 * Note: PMS5003 works at 9600 baud, 8 data bits, no parity, 1 stop bit
 * Data frame: 32 bytes total
 */

#include <Arduino.h>

// PMS5003 Serial Port Configuration
#define PMS_RX_PIN     16    // GPIO16 (RX2)
#define PMS_TX_PIN     17    // GPIO17 (TX2)
#define PMS_BAUD_RATE  9600

// LED indicator (optional)
#define LED_PIN         18    // GPIO2 (built-in LED on many ESP32 dev boards)
#define LED_ACTIVE_LOW  1    // 1 = LED connected to 3V3 (low active)

// PMS5003 Data Frame Structure (32 bytes total)
// According to Plantower PMS5003 datasheet:
// Bytes 0-1: Start bytes (0x42, 0x4D)
// Bytes 2-3: Frame length (0x001C = 28 bytes)
// Bytes 4-27: Measurement data (12 words = 24 bytes)
// Byte 28: Reserved or error code
// Byte 29: Frame ID or version (0x00)
// Byte 30: Device ID or version (often 0x14 for PMS5003)
// Byte 31: Checksum byte
struct PMS5003Data {
    uint8_t startByte1;      // 0x42
    uint8_t startByte2;      // 0x4D
    uint16_t frameLength;    // 28 = 0x00 0x1C
    uint16_t pm1_0_std;      // PM1.0 concentration (μg/m³) under standard particle
    uint16_t pm2_5_std;      // PM2.5 concentration (μg/m³) under standard particle
    uint16_t pm10_std;       // PM10 concentration (μg/m³) under standard particle
    uint16_t pm1_0_atm;      // PM1.0 concentration (μg/m³) under atmospheric environment
    uint16_t pm2_5_atm;      // PM2.5 concentration (μg/m³) under atmospheric environment
    uint16_t pm10_atm;       // PM10 concentration (μg/m³) under atmospheric environment
    uint16_t particles_0_3;  // Number of particles with diameter > 0.3μm in 0.1L air
    uint16_t particles_0_5;  // Number of particles with diameter > 0.5μm in 0.1L air
    uint16_t particles_1_0;  // Number of particles with diameter > 1.0μm in 0.1L air
    uint16_t particles_2_5;  // Number of particles with diameter > 2.5μm in 0.1L air
    uint16_t particles_5_0;  // Number of particles with diameter > 5.0μm in 0.1L air
    uint16_t particles_10;   // Number of particles with diameter > 10μm in 0.1L air
    uint8_t reserved;        // Byte 28: Reserved/Error code (often 0x00)
    uint8_t version;         // Byte 29: Frame ID/Version (often 0x00)
    uint8_t deviceId;        // Byte 30: Device ID (0x14 for PMS5003, 0x1D for PMS7003, etc.)
    uint8_t checksum;        // Byte 31: Checksum byte
};

// Global variables
static HardwareSerial pmsSerial(2);  // Use UART2 on ESP32
static PMS5003Data pmsData;
static uint8_t dataBuffer[32];
static size_t bufferIndex = 0;
static unsigned long lastDataTime = 0;

// LED control
static inline void ledWrite(bool on) {
#if LED_ACTIVE_LOW
    digitalWrite(LED_PIN, on ? LOW : HIGH);
#else
    digitalWrite(LED_PIN, on ? HIGH : LOW);
#endif
}

// Calculate checksum for PMS5003 data frame
// Frame is 32 bytes: checksum is sum of first 30 bytes (0-29)
// Byte 30 is some status/counter (not included in checksum)
// Byte 31 is the checksum byte itself
uint8_t calculateChecksum(uint8_t *data) {
    uint16_t sum = 0;
    for (int i = 0; i < 30; i++) {
        sum += data[i];
    }
    return (uint8_t)(sum & 0xFF);
}

// Parse received data frame
bool parsePMS5003Data() {
    // Verify start bytes
    if (dataBuffer[0] != 0x42 || dataBuffer[1] != 0x4D) {
        Serial.println("Error: Invalid start bytes");
        return false;
    }

    // Verify frame length
    uint16_t frameLength = (dataBuffer[2] << 8) | dataBuffer[3];
    if (frameLength != 28) {
        Serial.printf("Error: Invalid frame length: %d (expected 28)\n", frameLength);
        return false;
    }

    // Calculate and verify checksum
    uint8_t calculatedChecksum = calculateChecksum(dataBuffer);
    uint8_t receivedChecksum = dataBuffer[31];

    Serial.printf("Checksum: Calculated=0x%02X, Received=0x%02X\n",
                 calculatedChecksum, receivedChecksum);

    if (calculatedChecksum != receivedChecksum) {
        Serial.printf("Error: Checksum mismatch! Calculated: 0x%02X, Received: 0x%02X\n",
                     calculatedChecksum, receivedChecksum);
        // Debug: print sum calculation
        uint16_t sum = 0;
        for (int i = 0; i < 30; i++) {
            sum += dataBuffer[i];
            Serial.printf("Byte[%d]=0x%02X, sum=0x%04X\n", i, dataBuffer[i], sum);
        }
        Serial.printf("Final sum=0x%04X, checksum=0x%02X\n", sum, (uint8_t)(sum & 0xFF));
        return false;
    }

    // Convert big-endian to little-endian (PMS5003 uses big-endian, ESP32 uses little-endian)
    // Frame structure: 32 bytes total
    // Bytes 0-27: measurement data (12 words = 24 bytes)
    // Byte 28: reserved/error code
    // Byte 29: version/frame ID (often 0x00)
    // Byte 30: device ID (0x14 for PMS5003, etc.)
    // Byte 31: checksum byte
    pmsData.startByte1 = dataBuffer[0];
    pmsData.startByte2 = dataBuffer[1];
    pmsData.frameLength = (dataBuffer[2] << 8) | dataBuffer[3];
    pmsData.pm1_0_std = (dataBuffer[4] << 8) | dataBuffer[5];
    pmsData.pm2_5_std = (dataBuffer[6] << 8) | dataBuffer[7];
    pmsData.pm10_std = (dataBuffer[8] << 8) | dataBuffer[9];
    pmsData.pm1_0_atm = (dataBuffer[10] << 8) | dataBuffer[11];
    pmsData.pm2_5_atm = (dataBuffer[12] << 8) | dataBuffer[13];
    pmsData.pm10_atm = (dataBuffer[14] << 8) | dataBuffer[15];
    pmsData.particles_0_3 = (dataBuffer[16] << 8) | dataBuffer[17];
    pmsData.particles_0_5 = (dataBuffer[18] << 8) | dataBuffer[19];
    pmsData.particles_1_0 = (dataBuffer[20] << 8) | dataBuffer[21];
    pmsData.particles_2_5 = (dataBuffer[22] << 8) | dataBuffer[23];
    pmsData.particles_5_0 = (dataBuffer[24] << 8) | dataBuffer[25];
    pmsData.particles_10 = (dataBuffer[26] << 8) | dataBuffer[27];
    pmsData.reserved = dataBuffer[28];
    pmsData.version = dataBuffer[29];
    pmsData.deviceId = dataBuffer[30];
    pmsData.checksum = dataBuffer[31];

    Serial.println("Checksum OK! Data frame parsed successfully.");

    // Debug: print raw values for comparison
    Serial.println("\n=== Raw Data Analysis ===");
    Serial.printf("PM1.0 std - Bytes 4-5: 0x%02X 0x%02X = %d μg/m³\n",
                 dataBuffer[4], dataBuffer[5], pmsData.pm1_0_std);
    Serial.printf("PM2.5 std - Bytes 6-7: 0x%02X 0x%02X = %d μg/m³\n",
                 dataBuffer[6], dataBuffer[7], pmsData.pm2_5_std);
    Serial.printf("PM10  std - Bytes 8-9: 0x%02X 0x%02X = %d μg/m³\n",
                 dataBuffer[8], dataBuffer[9], pmsData.pm10_std);

    Serial.printf("PM1.0 atm - Bytes 10-11: 0x%02X 0x%02X = %d μg/m³\n",
                 dataBuffer[10], dataBuffer[11], pmsData.pm1_0_atm);
    Serial.printf("PM2.5 atm - Bytes 12-13: 0x%02X 0x%02X = %d μg/m³\n",
                 dataBuffer[12], dataBuffer[13], pmsData.pm2_5_atm);
    Serial.printf("PM10  atm - Bytes 14-15: 0x%02X 0x%02X = %d μg/m³\n",
                 dataBuffer[14], dataBuffer[15], pmsData.pm10_atm);

    Serial.printf("Particle count >0.3μm: %d (Bytes 16-17: 0x%02X 0x%02X)\n",
                 pmsData.particles_0_3, dataBuffer[16], dataBuffer[17]);
    Serial.printf("Particle count >0.5μm: %d (Bytes 18-19: 0x%02X 0x%02X)\n",
                 pmsData.particles_0_5, dataBuffer[18], dataBuffer[19]);

    Serial.printf("Device info: Reserved=0x%02X, Version=0x%02X, DeviceID=0x%02X, Checksum=0x%02X\n",
                 pmsData.reserved, pmsData.version, pmsData.deviceId, pmsData.checksum);

    return true;
}

// Print data to Serial Monitor
void printPMS5003Data() {
    Serial.println("\n====== PMS5003 Measurements ======");

    // Device info
    Serial.printf("Device ID: 0x%02X (0x14=PMS5003)", pmsData.deviceId);
    if (pmsData.deviceId == 0x14) {
        Serial.println(" - PMS5003");
    } else if (pmsData.deviceId == 0x1D) {
        Serial.println(" - PMS7003");
    } else {
        Serial.println();
    }
    Serial.printf("Version: 0x%02X, Reserved: 0x%02X\n", pmsData.version, pmsData.reserved);

    Serial.println("\n--- Standard Environment (μg/m³) ---");
    Serial.printf("PM1.0: %d", pmsData.pm1_0_std);
    if (pmsData.pm1_0_std > 50) Serial.print(" !!!");  // Warning for high values
    Serial.println();

    Serial.printf("PM2.5: %d", pmsData.pm2_5_std);
    // Chinese AQI classification
    if (pmsData.pm2_5_std <= 35) {
        Serial.print(" (优)");
    } else if (pmsData.pm2_5_std <= 75) {
        Serial.print(" (良)");
    } else if (pmsData.pm2_5_std <= 115) {
        Serial.print(" (轻度污染)");
    } else if (pmsData.pm2_5_std <= 150) {
        Serial.print(" (中度污染)");
    } else if (pmsData.pm2_5_std <= 250) {
        Serial.print(" (重度污染)");
    } else {
        Serial.print(" (严重污染)");
    }
    Serial.println();

    Serial.printf("PM10:  %d", pmsData.pm10_std);
    if (pmsData.pm10_std > 150) Serial.print(" !!!");  // Warning for high values
    Serial.println();

    Serial.println("\n--- Atmospheric Environment (μg/m³) ---");
    Serial.printf("PM1.0: %d\n", pmsData.pm1_0_atm);
    Serial.printf("PM2.5: %d\n", pmsData.pm2_5_atm);
    Serial.printf("PM10:  %d\n", pmsData.pm10_atm);

    Serial.println("\n--- Particle Count (per 0.1L) ---");
    Serial.printf(">0.3μm: %d\n", pmsData.particles_0_3);
    Serial.printf(">0.5μm: %d\n", pmsData.particles_0_5);
    Serial.printf(">1.0μm: %d\n", pmsData.particles_1_0);
    Serial.printf(">2.5μm: %d\n", pmsData.particles_2_5);
    Serial.printf(">5.0μm: %d\n", pmsData.particles_5_0);
    Serial.printf(">10μm:  %d", pmsData.particles_10);
    if (pmsData.particles_10 > 100) Serial.print("  (高粉尘环境)");
    Serial.println();

    Serial.println("=================================\n");
}

void setup() {
    // Initialize Serial Monitor
    Serial.begin(115200);
    delay(300);

    // Initialize PMS5003 Serial
    pmsSerial.begin(PMS_BAUD_RATE, SERIAL_8N1, PMS_RX_PIN, PMS_TX_PIN);

    // Initialize LED
    pinMode(LED_PIN, OUTPUT);
    ledWrite(false);

    // Print system info
    Serial.println();
    Serial.println("=== ESP32 PMS5003 Dust Sensor Test ===");
    Serial.printf("Chip: %s rev %d, %d core(s)\n",
                  ESP.getChipModel(), ESP.getChipRevision(), ESP.getChipCores());
    Serial.printf("CPU clock: %u MHz\n", getCpuFrequencyMhz());
    Serial.printf("Free heap: %u bytes\n", ESP.getFreeHeap());
    Serial.printf("PMS5003 UART: RX=GPIO%d, TX=GPIO%d, Baud=%d\n",
                  PMS_RX_PIN, PMS_TX_PIN, PMS_BAUD_RATE);
    Serial.println("Waiting for PMS5003 data...");
    Serial.println("(Sensor needs 30-60 seconds to warm up for stable readings)");
    Serial.println();

    lastDataTime = millis();
}

void loop() {
    // Read incoming data from PMS5003
    while (pmsSerial.available() > 0) {
        uint8_t byte = pmsSerial.read();

        // Store byte in buffer
        dataBuffer[bufferIndex] = byte;

        // For debugging: print first few bytes to see what we're receiving
        static bool debugPrinted = false;
        if (!debugPrinted && bufferIndex < 4) {
            Serial.printf("Byte[%d]: 0x%02X\n", bufferIndex, byte);
            if (bufferIndex == 3) debugPrinted = true;
        }

        // Check if we have a complete frame
        if (bufferIndex == 0 && byte != 0x42) {
            // Wait for first start byte
            continue;
        }

        if (bufferIndex == 1 && byte != 0x4D) {
            // Not a valid frame, reset
            bufferIndex = 0;
            continue;
        }

        bufferIndex++;

        // Full frame received
        if (bufferIndex >= 32) {
            // For debugging: print raw data
            Serial.println("\nRaw frame received:");
            for (int i = 0; i < 32; i++) {
                Serial.printf("%02X ", dataBuffer[i]);
                if ((i + 1) % 16 == 0) Serial.println();
            }

            // Parse and validate data
            if (parsePMS5003Data()) {
                // Print data every 2 seconds to avoid flooding serial monitor
                static unsigned long lastPrintTime = 0;
                unsigned long now = millis();

                if (now - lastPrintTime >= 2000) {
                    printPMS5003Data();
                    lastPrintTime = now;

                    // Blink LED to indicate data received
                    ledWrite(true);
                    delay(50);
                    ledWrite(false);
                }

                lastDataTime = millis();
            }
            bufferIndex = 0;
            debugPrinted = false; // Reset debug flag for next frame
        }
    }

    // Check if sensor is not sending data (timeout after 10 seconds)
    if (millis() - lastDataTime > 10000) {
        Serial.println("Warning: No data from PMS5003 for 10 seconds!");
        Serial.println("Check wiring and power supply.");

        // Slow blink to indicate error
        ledWrite(true);
        delay(100);
        ledWrite(false);
        delay(900);

        lastDataTime = millis();
    }

    // Small delay to prevent CPU hogging
    delay(10);
}
