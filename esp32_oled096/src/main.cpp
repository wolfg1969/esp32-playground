/*
 * ESP32 + 0.96寸 I2C OLED 诊断+运行固件 v4（SSD1315/CH1115/SSD1306 兼容，128x64）
 *
 * 接线：
 *   显示屏 SDA -> ESP32 GPIO23
 *   显示屏 SCL -> ESP32 GPIO22
 *   显示屏 VCC -> 3V3
 *   显示屏 GND -> GND
 *   User LED   -> GPIO18（低电平点亮）
 *
 * LED 状态（GPIO18，低电平亮）：
 *   快闪 5Hz     : 正在探测/诊断 I2C
 *   慢闪 1Hz     : 总线不通或显示初始化失败，每 5s 自动重试
 *   每 1s 短闪   : OLED 正常运行（含每 30s 健康复查，失败自动转入修复）
 *
 * 背景：[259]=ESP_ERR_INVALID_STATE 在新版 HAL 中由 NACK 引起；v2 日志显示
 *   开机地址探测 ACK、之后所有带数据写入 NACK。v4 用写入阶梯定位失败层级，
 *   并在总线失联若干次后 Wire.end()+重  begin() 自恢复。
 *
 * 错误码对照（endTransmission 返回值）：
 *   0=ACK  1=数据长度超缓冲  2=地址NACK  3=数据NACK  4=超时/其他
 */
#include <Arduino.h>
#include <Wire.h>
#include <esp_log.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

#define I2C_SDA_PIN     23
#define I2C_SCL_PIN     22
#define SCREEN_I2C_FREQ 100000    /* 100kHz 稳定优先 */
#define I2C_TIMEOUT_MS  50

#define LED_PIN         18        /* User LED，低电平点亮 */
#define SCREEN_WIDTH    128
#define SCREEN_HEIGHT   64
#define OLED_RESET      -1

/* -------- 全局 -------- */
/* 关键：构造时显式给 clkDuring=clkAfter=100kHz。
   默认是 400kHz/100kHz，库在每次传输前后调 Wire.setClock 换频；
   arduino-esp32 3.x 新 HAL 换频时会对所有设备做 rm/add device，
   与在途事务交错会产生大量 ESP_ERR_INVALID_STATE [259] 刷屏。
   固定 100kHz 后没有任何换频发生。 */
static Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET,
                                SCREEN_I2C_FREQ, SCREEN_I2C_FREQ);
static uint8_t oledAddr = 0;
static bool    oledOk   = false;
static bool    wireUp   = false;

/* ---------------- LED 状态机（非阻塞） ---------------- */
typedef enum { LED_OFF, LED_SEARCH, LED_ERROR, LED_OK } led_mode_t;
static led_mode_t ledMode = LED_OFF;

static inline void ledWrite(bool on) {
    digitalWrite(LED_PIN, on ? LOW : HIGH);   /* 低电平点亮 */
}

static void ledUpdate() {
    uint32_t now = millis();
    switch (ledMode) {
    case LED_OFF:    ledWrite(false);                 break;
    case LED_SEARCH: ledWrite((now / 100) % 2 == 0);  break;
    case LED_ERROR:  ledWrite((now / 500) % 2 == 0);  break;
    case LED_OK:     ledWrite((now % 1000) < 50);     break;
    }
}

/* ---------------- I2C 基础 ---------------- */
static bool wireStartOnce() {
    if (wireUp) return true;
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);   /* 全程只初始化一次，复位走 end() */
    Wire.setClock(SCREEN_I2C_FREQ);
    Wire.setTimeOut(I2C_TIMEOUT_MS);
    wireUp = true;
    return true;
}

static void wireReset() {
    Serial.println("[bus] Wire.end() -> re-begin recovery");
    Wire.end();
    wireUp = false;
    delay(20);
    wireStartOnce();
}

static uint8_t probeAddr(uint8_t a) {
    Wire.beginTransmission(a);
    return Wire.endTransmission();
}

static const char* errName(uint8_t r) {
    switch (r) {
    case 0: return "ACK OK";
    case 1: return "data too long";
    case 2: return "NACK@address";
    case 3: return "NACK@data";
    case 4: return "timeout/other";
    default:return "unknown";
    }
}

/* 2 字节 NOP 命令写 (0x00 0xE3)：最小自检传输，不改变任何配置 */
static uint8_t nopWrite(uint8_t addr) {
    Wire.beginTransmission(addr);
    Wire.write((uint8_t)0x00);
    Wire.write((uint8_t)0xE3);   /* SSD1306 NOP */
    return Wire.endTransmission();
}

/* 开机全总线扫描（只跑一次） */
static void i2cScanOnce() {
    Serial.println();
    Serial.println("--- I2C bus scan (SDA=GPIO23, SCL=GPIO22) ---");
    uint8_t found = 0;
    for (uint8_t addr = 1; addr < 127; addr++) {
        if (Wire.beginTransmission(addr), Wire.endTransmission() == 0) {
            Serial.printf("  device: 0x%02X%s\n", addr,
                          (addr == 0x3C || addr == 0x3D) ? "  <- OLED candidate" : "");
            found++;
        }
    }
    if (found == 0) Serial.println("  !! no device found !!");
    Serial.printf("  total: %u device(s)\n", found);
}

/* ---------------- 写入阶梯：定位 NACK 层级 ----------------
 * 返回 -1=全部通过；否则返回失败级号
 *  1 单字节控制字      0x00
 *  2 单条命令          0x00,0xAE        (display off)
 *  3 命令流 Co=0       0x00,0xA8,0x3F,0xD3,0x00
 *  4 小数据流          0x40 + 16 字节
 *  5 大数据流          0x40 + 99 字节
 * SSD1306/SSD1315/CH1115 全部应通过；仅 3 失败 -> 芯片不支持 Co=0 流(需换驱动)
 * 仅 4/5 失败 -> 数据控制字问题；全 1..5 失败但地址 ACK -> 电源/接触/芯片异常
 */
static int16_t writeLadder(uint8_t addr) {
    uint8_t r;

    Wire.beginTransmission(addr); Wire.write((uint8_t)0x00);
    r = Wire.endTransmission();
    Serial.printf("  W1 single ctrl 0x00            : %u (%s)\n", r, errName(r));
    if (r) return 1;

    Wire.beginTransmission(addr);
    Wire.write((uint8_t)0x00); Wire.write((uint8_t)0xAE);   /* display off */
    r = Wire.endTransmission();
    Serial.printf("  W2 cmd  [00 AE]                : %u (%s)\n", r, errName(r));
    if (r) return 2;

    Wire.beginTransmission(addr);
    Wire.write((uint8_t)0x00);
    Wire.write((uint8_t)0xA8); Wire.write((uint8_t)0x3F);
    Wire.write((uint8_t)0xD3); Wire.write((uint8_t)0x00);
    r = Wire.endTransmission();
    Serial.printf("  W3 cmd-stream Co=0 (5 bytes)   : %u (%s)\n", r, errName(r));
    if (r) return 3;

    Wire.beginTransmission(addr);
    Wire.write((uint8_t)0x40);
    for (uint8_t i = 0; i < 16; i++) Wire.write((uint8_t)0x00);
    r = Wire.endTransmission();
    Serial.printf("  W4 data-stream 0x40+16 bytes   : %u (%s)\n", r, errName(r));
    if (r) return 4;

    Wire.beginTransmission(addr);
    Wire.write((uint8_t)0x40);
    for (uint8_t i = 0; i < 99; i++) Wire.write((uint8_t)0x00);
    r = Wire.endTransmission();
    Serial.printf("  W5 big data 0x40+99 bytes      : %u (%s)\n", r, errName(r));
    if (r) return 5;

    return -1;
}

static void diagAndInit(bool doFullScan) {
    ledMode = LED_SEARCH;

    if (!wireUp) wireStartOnce();
    if (doFullScan) i2cScanOnce();

    /* 选地址：0x3C 优先，其次 0x3D */
    oledAddr = 0;
    if (probeAddr(0x3C) == 0)      oledAddr = 0x3C;
    else if (probeAddr(0x3D) == 0) oledAddr = 0x3D;

    Serial.printf("--- probe 0x3C/0x3D -> addr 0x%02X ---\n", oledAddr);
    if (oledAddr == 0) {
        ledMode = LED_ERROR;
        Serial.println("no OLED address ACK (will retry every 5 s)");
        return;
    }

    Serial.printf("--- write ladder on 0x%02X ---\n", oledAddr);
    int16_t stage = writeLadder(oledAddr);
    if (stage != -1) {
        ledMode = LED_ERROR;
        Serial.printf("LADDER FAILED at W%d (addr ACKs but writes NACK)\n", stage);
        return;
    }
    Serial.println("ladder all ACK -> device healthy");

    /* 自检 D（库无关判别）：绕开 Adafruit 库，手工最小初始化 + 全像素点亮。
       面板亮 -> 硬件完好，问题在库/初始化交互；
       全黑但 ACK -> 才指向硬件（供电/电荷泵/面板） */
    Wire.beginTransmission(oledAddr); Wire.write((uint8_t)0x00);
    Wire.write((uint8_t)0x8D); Wire.write((uint8_t)0x14); /* 电荷泵开 */
    Wire.write((uint8_t)0xAF);                            /* 显示开 */
    Wire.write((uint8_t)0xA5);                            /* 全像素开 */
    uint8_t rRaw = Wire.endTransmission();
    Serial.printf("raw blast (no library): %s -> screen BLAST full-bright 3 s NOW\n", errName(rRaw));
    delay(3000);
    Wire.beginTransmission(oledAddr); Wire.write((uint8_t)0x00);
    Wire.write((uint8_t)0xA4); Wire.write((uint8_t)0xAE); /* 恢复并关显示 */
    Wire.endTransmission();
    Serial.println("raw test done -> library begin");

    if (!display.begin(SSD1306_SWITCHCAPVCC, oledAddr, true, false)) {
        ledMode = LED_ERROR;
        Serial.println("ERROR: SSD1306 driver begin failed (malloc?)");
        return;
    }
    /* 自检 A：库初始化之后，总线是否仍可写（区分"库初始化破坏总线" vs "芯片侧问题"） */
    Serial.printf("post-begin NOP write: %s\n", errName(nopWrite(oledAddr)));

    /* 自检 C（硬件判别）：0xA5 全像素点亮，不经显示 RAM、不吃初始化配置。
       全屏爆亮 2 秒 -> 面板+供电 OK，问题在软件/初始化侧；
       依旧全黑 -> I2C 链路又全 ACK 的话，才指向硬件（供电/电荷泵/面板） */
    Wire.beginTransmission(oledAddr);
    Wire.write((uint8_t)0x00); Wire.write((uint8_t)0xA5);
    uint8_t rAll = Wire.endTransmission();
    Serial.printf("all-pixel test 0xA5: %s -> screen should BLAST full-bright NOW\n", errName(rAll));
    delay(2000);
    Wire.beginTransmission(oledAddr);
    Wire.write((uint8_t)0x00); Wire.write((uint8_t)0xA4);
    Wire.endTransmission();
    Serial.println("0xA4 restore -> flash over");

    oledOk  = true;
    ledMode = LED_OK;
    Serial.printf("SSD1306-class init OK at 0x%02X (128x64), LED heartbeat on\n", oledAddr);
}

/* ---------------- 测试页 ---------------- */
static void pageSplash() {
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);
    display.setTextSize(2);
    display.setCursor(8, 10); display.print("ESP32");
    display.setTextSize(1);
    display.setCursor(8, 34); display.print("0.96\" OLED I2C Test");
    display.setCursor(8, 46); display.printf("SDA=%d SCL=%d", I2C_SDA_PIN, I2C_SCL_PIN);
    display.setCursor(8, 56); display.printf("addr 0x%02X %dkHz", oledAddr, SCREEN_I2C_FREQ / 1000);
    display.display();
    /* 自检 B：首帧写入之后，总线/芯片是否仍 ACK（区分"帧数据被 NACK" vs "传输假成功"） */
    Serial.printf("post-frame NOP write: %s\n", errName(nopWrite(oledAddr)));
    Serial.println("[1] splash page");
    delay(2500);
}

static void pageFontSizes() {
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 0);
    display.setTextSize(1); display.println("Size1: 123 abc");
    display.setTextSize(2); display.println("Size2");
    display.setTextSize(3); display.print("S3");
    display.display();
    Serial.println("[2] font sizes");
    delay(2500);
}

static void pageGraphics() {
    display.clearDisplay();
    display.drawLine(0, 0, 127, 63, SSD1306_WHITE);
    display.drawLine(127, 0, 0, 63, SSD1306_WHITE);
    display.drawCircle(32, 32, 12, SSD1306_WHITE);
    display.drawRect(84, 20, 28, 20, SSD1306_WHITE);
    display.fillTriangle(64, 4, 58, 14, 70, 14, SSD1306_WHITE);
    display.display();
    Serial.println("[3] graphics");
    delay(2500);
}

static void pageInvertDim() {
    Serial.println("[4] invert 2s -> dim 2s -> normal");
    display.invertDisplay(true);
    delay(2000);
    display.invertDisplay(false);
    display.dim(true);
    delay(2000);
    display.dim(false);
}

static void pageCounterInit() {
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 0);
    display.println("Running counter ...");
    display.setTextSize(2);
    display.setTextColor(SSD1306_WHITE, SSD1306_BLACK);
    display.display();
}

static void pageCounterLoop() {
    static uint32_t lastMs = 0, lastFps = 0, lastBeat = 0;
    static uint16_t frames = 0, fps = 0;
    uint32_t now = millis();
    frames++;

    if (now - lastFps >= 1000) {
        fps = frames;
        frames = 0;
        lastFps = now;
    }
    if (now - lastMs < 100) return;
    lastMs = now;

    display.fillRect(0, 16, SCREEN_WIDTH, 48, SSD1306_BLACK);
    display.setCursor(0, 20);
    display.printf("%7lu s", (unsigned long)(now / 1000));
    display.setCursor(0, 44);
    display.setTextSize(1);
    display.printf("uptime %lus  fps:%u", (unsigned long)(now / 1000), fps);
    display.setTextSize(2);
    display.display();

    if (now - lastBeat >= 30000) {
        Serial.printf("[heart] uptime %lu s, fps %u, heap %u\n",
                      (unsigned long)(now / 1000), fps, ESP.getFreeHeap());
        lastBeat = now;
    }
}

/* ---------------- setup / loop ---------------- */
void setup() {
    Serial.begin(115200);
    delay(300);

    /* 静音 ESP-IDF/HAL 的逐条错误日志，防止刷屏；
       自己代码里的关键摘要仍通过 Serial.printf 输出 */
    esp_log_level_set("*", ESP_LOG_NONE);
    esp_log_level_set("esp32-hal-i2c-ng.c", ESP_LOG_NONE);

    pinMode(LED_PIN, OUTPUT);
    ledWrite(false);

    Serial.println();
    Serial.println("=== ESP32 0.96\" I2C OLED Test v5.3 (begin-args fixed) ===");
    Serial.printf("Chip : %s rev %d, %d core(s)\n",
                  ESP.getChipModel(), ESP.getChipRevision(), ESP.getChipCores());
    Serial.printf("I2C  : SDA=GPIO%d, SCL=GPIO%d, %d Hz fixed, timeout %dms\n",
                  I2C_SDA_PIN, I2C_SCL_PIN, SCREEN_I2C_FREQ, I2C_TIMEOUT_MS);
    Serial.println("LED(GPIO18): fast=probing, slow=error, 1s-pulse=OK");

    diagAndInit(true);

    if (oledOk) {
        display.setTextColor(SSD1306_WHITE);
        pageSplash(); pageFontSizes(); pageGraphics();
        pageInvertDim(); pageCounterInit();
        Serial.println("=== static tests done, counter loop ===");
    } else {
        Serial.println("diag not passed, will retry every 5 s ...");
    }
}

void loop() {
    static uint32_t lastRetry = 0;
    static uint8_t  deadStrikes = 0;

    ledUpdate();

    if (!oledOk) {
        if (millis() - lastRetry >= 5000) {
            lastRetry = millis();
            ledMode = LED_SEARCH;

            if (!wireUp) wireStartOnce();
            uint8_t a = (probeAddr(0x3C) == 0) ? 0x3C
                      : (probeAddr(0x3D) == 0) ? 0x3D : 0;

            if (a) {
                oledAddr = a;
                deadStrikes = 0;
                diagAndInit(false);
                if (oledOk) {
                    display.setTextColor(SSD1306_WHITE);
                    pageSplash(); pageFontSizes(); pageGraphics();
                    pageInvertDim(); pageCounterInit();
                    Serial.println("=== OLED recovered, counter loop ===");
                }
            } else {
                deadStrikes++;
                ledMode = LED_ERROR;
                if (deadStrikes >= 4) {
                    deadStrikes = 0;
                    wireReset();     /* 连续失联 -> 重建 I2C 外设 */
                }
            }
        }
        delay(5);
        return;
    }

    /* 运行中每 30s 一次健康探测 */
    static uint32_t lastHealth = 0;
    uint32_t now = millis();
    if (now - lastHealth >= 30000) {
        lastHealth = now;
        if (probeAddr(oledAddr) != 0) {
            Serial.println("[health] OLED stopped ACKing -> recovery mode");
            oledOk = false;
            ledMode = LED_ERROR;
        }
    }

    pageCounterLoop();
    delay(5);
}
