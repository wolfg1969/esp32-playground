/*
 * ESP32 Dev Board (custom, ESP32-D0WD-V3) - LED blink test
 * LED connected to GPIO18.
 *
 * If the LED never lights up but the board clearly resets/blinks inverted,
 * set LED_ACTIVE_LOW to 1 (LED wired to 3V3 instead of GND).
 */
#include <Arduino.h>

#define LED_PIN         18
#define LED_ACTIVE_LOW  1        /* 1 = LED 接 3V3（低电平点亮） */
#define BLINK_MS        500      /* 半周期：500ms 亮 / 500ms 灭 = 1Hz */

static inline void ledWrite(bool on) {
#if LED_ACTIVE_LOW
    digitalWrite(LED_PIN, on ? LOW : HIGH);
#else
    digitalWrite(LED_PIN, on ? HIGH : LOW);
#endif
}

void setup() {
    Serial.begin(115200);
    delay(300);

    pinMode(LED_PIN, OUTPUT);
    ledWrite(false);

    Serial.println();
    Serial.println("=== ESP32 LED blink test ===");
    Serial.printf("Chip      : %s rev %d, %d core(s)\n",
                  ESP.getChipModel(), ESP.getChipRevision(), ESP.getChipCores());
    Serial.printf("CPU clock : %u MHz\n", getCpuFrequencyMhz());
    Serial.printf("Flash     : %u MB\n", ESP.getFlashChipSize() / (1024 * 1024));
    Serial.printf("Free heap : %u bytes\n", ESP.getFreeHeap());
    Serial.printf("LED       : GPIO%d (%s active)\n",
                  LED_PIN, LED_ACTIVE_LOW ? "LOW" : "HIGH");
    Serial.println("Blinking at 1 Hz ...");
}

void loop() {
    ledWrite(true);
    Serial.println("LED ON");
    delay(BLINK_MS);

    ledWrite(false);
    Serial.println("LED OFF");
    delay(BLINK_MS);
}
