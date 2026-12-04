/*
 * Philips HX7630 电动牙刷 24C02 EEPROM 备份程序
 *
 * 功能：通过 I2C 读取整颗 24C02（256 字节），以十六进制方式从串口打印，
 *       共 16 行 × 16 字节。把串口输出保存成文本文件，即完成备份。
 *       每次完整读取做两遍并逐字节比对（校验），两遍一致才输出最终 dump。
 *
 * 接线（ESP32 → 24C02）：
 *   GPIO21 (SDA) → SDA
 *   GPIO22 (SCL) → SCL
 *   GPIO18 (LED) → 状态灯（低电平点亮，经限流电阻接 LED 到 VCC）
 *   GND          → A0/A1/A2/WP/GND
 *   3V3          → VCC（若芯片是 5V 版本且需电平适配，请先确认，避免损坏）
 *
 * 状态灯（GPIO18，低电平点亮）：
 *   常亮   = 上电/等待/进行中
 *   快速闪 = 读取出错或校验不一致（需检查接线后复位重试）
 *   熄灭   = 备份成功完成，可保存文本后断电
 *
 * 使用说明：
 *   1. 先拔掉牙刷电池，从主板上引出 I2C 引脚（不要在带电工作的板子上直接操作）。
 *   2. 上电后，程序会先扫描 I2C 总线，自动确定 24C02 的地址（0x50~0x57）。
 *   3. 找到后自动读取（两遍校验）并打印全部 256 字节。串口监视器请关闭
 *      “显示时间戳”，保持输出为纯十六进制文本，直接复制保存为 .txt 即可。
 */

#include <Arduino.h>
#include <Wire.h>

#define EEPROM_SDA         21
#define EEPROM_SCL         22
#define STATUS_LED         18

// 24C02 共 256 字节（16 行 × 16 字节）
#define EEPROM_SIZE        256
#define CHUNK              16      // 每次最多读 16 字节，稳妥分段
#define BYTES_PER_LINE     16

// 读取次数（校验用）：读 N 遍并逐字节比对
#define READ_PASSES        2

static bool g_dumpOk = false;   // 备份是否成功
static bool g_error    = false; // 是否发生过错误（用于状态灯快速闪）

#define LED_ON()   digitalWrite(STATUS_LED, LOW)   // 低电平点亮
#define LED_OFF()  digitalWrite(STATUS_LED, HIGH)  // 高电平熄灭

// 读整颗 24C02 到 out[]，返回 256 字节中的有效字节数；出错时记录 g_error。
// 成功返回 EEPROM_SIZE，失败返回 < EEPROM_SIZE。
uint16_t readEeprom(uint8_t devAddr, uint8_t *out) {
    uint8_t buf[CHUNK];
    uint16_t got = 0;

    for (uint16_t offset = 0; offset < EEPROM_SIZE; offset += CHUNK) {
        // 发起读：先写起始地址，再读 CHUNK 字节
        Wire.beginTransmission(devAddr);
        Wire.write(offset);                       // 24C02 地址只需 1 字节
        if (Wire.endTransmission(false) != 0) {   // false = 不发 STOP，续读
            Serial.printf("[error] 写地址失败 @ offset 0x%02X\n", offset);
            g_error = true;
            return got;
        }

        size_t n = Wire.requestFrom((int)devAddr, (int)CHUNK);
        for (size_t i = 0; i < n && (offset + i) < EEPROM_SIZE; i++) {
            buf[i] = Wire.read();
        }
        if (n < CHUNK) {
            // 未读满整段：已读部分写入，缺的部分填 0xFF 占位
            for (size_t i = n; i < CHUNK; i++) buf[i] = 0xFF;
            Serial.printf("[warn] 只读到 %u/16 字节 @ offset 0x%02X\n",
                          (unsigned)n, offset);
            g_error = true;
        }

        for (size_t i = 0; i < CHUNK; i++) {
            out[offset + i] = buf[i];
        }
        got += CHUNK;
    }
    return got;
}

void printDump(const uint8_t *data) {
    Serial.println("--- BEGIN EEPROM DUMP ---");
    for (uint16_t off = 0; off < EEPROM_SIZE; off += BYTES_PER_LINE) {
        for (uint16_t i = 0; i < BYTES_PER_LINE; i++) {
            Serial.printf("%02X ", data[off + i]);
        }
        Serial.println();
    }
    Serial.println("--- END EEPROM DUMP ---");
}

void setup() {
    Serial.begin(115200);
    delay(200);

    // 状态灯：低电平点亮，上电即常亮表示“工作中”
    pinMode(STATUS_LED, OUTPUT);
    LED_ON();

    Serial.println();
    Serial.println("=== 24C02 EEPROM Backup (Philips HX7630) ===");

    Wire.begin(EEPROM_SDA, EEPROM_SCL);
    Wire.setClock(100000);          // 24C02 支持的标准速率，100kHz 最稳

    // 第一步：扫描总线，自动确定设备地址
    uint8_t devAddr = 0;
    Serial.println("[scan] I2C bus scan (0x08..0x77):");
    for (uint8_t addr8 = 0x08; addr8 <= 0x77; addr8++) {
        Wire.beginTransmission(addr8);
        if (Wire.endTransmission() == 0) {
            Serial.printf("  found device at 0x%02X (write)\n", addr8);
            devAddr = addr8;      // 记录（最后一个命中者）
        }
    }

    if (devAddr == 0) {
        Serial.println("[error] 未找到任何 I2C 设备！请检查接线 / 供电 / 上拉电阻。");
        g_error = true;
        // 进入错误闪烁态
        while (true) {
            LED_ON();  delay(150);
            LED_OFF(); delay(150);
        }
    }

    // 24C02 的 A0~A2 决定 7 位地址高 3 位，0x50~0x57
    bool isEeprom = (devAddr >= 0x50 && devAddr <= 0x57);
    if (!isEeprom) {
        Serial.printf("[warn] 找到的地址 0x%02X 不在 24C02 范围(0x50~0x57)，"
                      "但设备身份未确认，仍尝试读取。\n", devAddr);
    }
    Serial.printf("[info] 使用设备地址 0x%02X 开始读取（%d 遍校验）...\n",
                  devAddr, READ_PASSES);

    // 第二步：读 READ_PASSES 遍，逐字节比对校验
    static uint8_t passes[READ_PASSES][EEPROM_SIZE];
    bool consistent = true;

    for (int p = 0; p < READ_PASSES; p++) {
        Serial.printf("[info] 第 %d/%d 遍读取...\n", p + 1, READ_PASSES);
        uint16_t got = readEeprom(devAddr, passes[p]);
        if (got != EEPROM_SIZE) {
            Serial.printf("[error] 第 %d 遍读取不完整（%u/256 字节）。\n",
                          p + 1, got);
            consistent = false;
            break;
        }
        if (p > 0) {
            // 与上一遍逐字节比对
            size_t diff = 0;
            for (uint16_t i = 0; i < EEPROM_SIZE; i++) {
                if (passes[p][i] != passes[p - 1][i]) diff++;
            }
            if (diff != 0) {
                Serial.printf("[error] 第 %d 遍与第 %d 遍有 %u 字节不一致！\n",
                              p + 1, p, (unsigned)diff);
                consistent = false;
                break;
            }
            Serial.printf("[ok] 第 %d 遍与第 %d 遍一致（%u 字节全部相同）。\n",
                          p + 1, p, (unsigned)EEPROM_SIZE);
        }
    }

    // 第三步：一致才输出最终 dump；否则进入错误闪烁态
    if (consistent) {
        printDump(passes[0]);
        Serial.println("[done] 备份完成且校验通过（两遍读取一致）。"
                       "将上方 16 行十六进制文本保存为 .txt 即可。");
        g_dumpOk = true;
        LED_OFF();               // 成功：状态灯熄灭
    } else {
        Serial.println("[error] 校验未通过，未输出 dump。请检查接线/供电后复位重试。");
        g_error = true;
        while (true) {           // 错误闪烁态
            LED_ON();  delay(150);
            LED_OFF(); delay(150);
        }
    }
}

void loop() {
    // dump 在 setup 里一次性完成；成功则灯已熄灭，失败则卡在错误闪烁态。
    delay(1000);
}
