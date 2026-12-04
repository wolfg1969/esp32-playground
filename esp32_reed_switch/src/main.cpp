/*
 * 单簧管（干簧管 / reed switch）模块状态检测
 *
 * 接线：
 *   - 模块 DATA/DO  -> ESP32 GPIO22  （输入，内部上拉）
 *   - 模块 VCC      -> 3V3
 *   - 模块 GND      -> GND
 *   - LED 阳极      -> 3V3（串限流电阻 220~1kΩ）
 *     LED 阴极      -> GPIO18        （低电平点亮）
 *
 * 显示逻辑：
 *   单簧管"接通"（闭合 / 磁铁靠近） -> LED 常亮
 *   单簧管"断开"（开路 / 磁铁离开） -> LED 闪烁（500ms 亮 / 500ms 灭）
 *
 * 极性说明（重要）：
 *   REED_CLOSED_LEVEL 定义"接通"时 DATA 线的电平。
 *   - LOW  ：裸干簧管一端接 GND、或常见的 LM393 比较器模块（靠近磁铁时 DO 拉低）—— 默认
 *   - HIGH ：模块输出为高有效（靠近磁铁时 DO 变高）
 *   上电后串口会打印 GPIO22 的原始电平，若状态与实物相反，只改这一行即可。
 */
#include <Arduino.h>

#define REED_PIN            22      /* DATA 线 */
#define LED_PIN             18      /* LED，低电平点亮 */
#define REED_CLOSED_LEVEL   LOW     /* "接通" 时的电平：LOW 或 HIGH */
#define DEBOUNCE_MS         20      /* 消抖时间 */
#define BLINK_MS            500     /* 断开时闪烁半周期：500ms 亮 / 500ms 灭 = 1Hz */
#define HEARTBEAT_MS        5000    /* 无变化时每 5s 打印一次当前状态 */

static bool     reedClosed   = false;   /* 消抖后的状态：true = 接通 */
static bool     lastRaw      = false;
static bool     ledOn        = false;
static uint32_t lastChangeMs = 0;
static uint32_t lastBlinkMs  = 0;
static uint32_t lastPrintMs  = 0;

static inline void ledWrite(bool on) {
    ledOn = on;
    digitalWrite(LED_PIN, on ? LOW : HIGH);   /* 低电平点亮 */
}

void setup() {
    Serial.begin(115200);
    delay(300);                              /* 等 UART 稳定 */

    pinMode(LED_PIN, OUTPUT);
    ledWrite(false);                         /* 先灭 */

    pinMode(REED_PIN, INPUT_PULLUP);

    Serial.println();
    Serial.println("=== 单簧管状态检测 ===");
    Serial.printf("Chip       : %s rev %d, %d core(s)\n",
                  ESP.getChipModel(), ESP.getChipRevision(), ESP.getChipCores());
    Serial.printf("DATA       : GPIO%d (INPUT_PULLUP)\n", REED_PIN);
    Serial.printf("LED        : GPIO%d (低电平点亮)\n", LED_PIN);
    Serial.printf("判定为\"接通\" : GPIO%d = %s\n", REED_PIN,
                  REED_CLOSED_LEVEL == LOW ? "LOW" : "HIGH");
    Serial.println("接通 -> 常亮    断开 -> 闪烁(1Hz)");

    /* 初始化：直接按当前电平给一次状态 */
    reedClosed = (digitalRead(REED_PIN) == REED_CLOSED_LEVEL);
    lastRaw = reedClosed;
    ledWrite(reedClosed);                    /* 接通则立刻常亮，断开由 loop 接管闪烁 */
    lastBlinkMs = millis();
    lastPrintMs = millis();

    Serial.printf("初始状态   : %s (GPIO%d=%s)\n",
                  reedClosed ? "接通 -> LED 常亮" : "断开 -> LED 闪烁",
                  REED_PIN, digitalRead(REED_PIN) ? "HIGH" : "LOW");
    Serial.println("等待状态变化 ...");
}

void loop() {
    bool rawClosed = (digitalRead(REED_PIN) == REED_CLOSED_LEVEL);
    uint32_t now = millis();

    if (rawClosed != lastRaw) {
        lastRaw = rawClosed;
        lastChangeMs = now;                  /* 电平抖动，重新计时 */
    }

    /* 电平稳定超过消抖时间才认账 */
    if (lastRaw != reedClosed && (now - lastChangeMs) >= DEBOUNCE_MS) {
        reedClosed = lastRaw;
        lastBlinkMs = now;
        if (reedClosed) {
            ledWrite(true);                  /* 接通：常亮 */
        } else {
            ledWrite(false);                 /* 断开：从"灭"开始闪 */
        }
        Serial.printf("[%8lu ms] 状态变化: %s  (GPIO%d=%s)\n",
                      (unsigned long)now,
                      reedClosed ? "接通/闭合 -> LED 常亮" : "断开/开路 -> LED 闪烁",
                      REED_PIN, digitalRead(REED_PIN) ? "HIGH" : "LOW");
        lastPrintMs = now;
    }

    if (reedClosed) {
        /* 常亮：确保 LED 一直点着（不占用阻塞延时） */
        if (!ledOn) ledWrite(true);
    } else {
        /* 闪烁：非阻塞翻转 */
        if ((now - lastBlinkMs) >= BLINK_MS) {
            lastBlinkMs = now;
            ledWrite(!ledOn);
        }
    }

    /* 心跳，方便确认程序还活着 */
    if (now - lastPrintMs >= HEARTBEAT_MS) {
        Serial.printf("[%8lu ms] 当前: %s  (GPIO%d=%s)\n",
                      (unsigned long)now,
                      reedClosed ? "接通/常亮" : "断开/闪烁",
                      REED_PIN, digitalRead(REED_PIN) ? "HIGH" : "LOW");
        lastPrintMs = now;
    }

    delay(1);
}
