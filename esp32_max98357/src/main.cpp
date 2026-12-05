/*
 * MAX98357 I2S 功放模块测试程序（立体声 / 双声道喇叭测试）
 *
 * 硬件：ESP32 自制开发板 + 自制 MAX98357A 立体声模块（一块模块上两路功放，
 *       左、右喇叭各由一个 MAX98357A 驱动，模块已把两路 SD 脚按左右声道接好）
 * 功能：在一块立体声模块上做 16bit 立体声输出，让左右喇叭轮流、交替、同时发声，
 *       一次验证：
 *         - I2S 总线与模块工作是否正常；
 *         - 左右两个声道接线是否正确、两个喇叭是否都能响。
 *
 * 示例接线（详细说明见本目录 README.md，均为模块标称引脚名）：
 *   +-----------------+
 *   | VIN  -> 3.3V/5V |
 *   | GND  -> GND     |
 *   | BCLK -> GPIO 25 |
 *   | LRC  -> GPIO 26 |
 *   | DIN  -> GPIO 33 |
 *   | SD   -> 3.3V    |
 *   | GAIN -> 悬空    |
 *   +-----------------+
 *
 * 立体声原理：
 *   MAX98357A 单颗只有 1 路喇叭输出，靠 SD 脚电平选择播放哪个声道（通道选择法）：
 *     SD 高电平（接 VIN/3.3V / 悬空上拉）→ 播放“左”声道 (L+R)
 *     SD 低电平（接 GND）                 → 播放“右”声道 ((L+R)/2)
 *   自制立体声模块内部让一颗 MAX98357A 的 SD 接高电平做左声道、
 *   另一颗的 SD 接低电平做右声道，两根芯片共用同一组 BCLK / LRC / DIN，
 *   于是 ESP32 只需一组 I2S 引脚就能驱动左右两个喇叭。
 *   模块喇叭输出为 BTL 差分输出，喇叭两端都**不能接地**。
 *
 * 操作：串口监视器 115200，每轮测试结束后 4 秒内输入命令（回车生效）：
 *   a = 再跑一轮   1 = 只测左声道   2 = 只测右声道   3 = 只测双声道
 *   i = 交换 L/R（补偿左右喇叭接反或视线镜像）   h = 帮助
 */

#include <Arduino.h>
#if __has_include(<ESP_I2S.h>)
#include <ESP_I2S.h>
#else
#include <I2S.h>
using I2SClass = I2S;
#endif
#include <math.h>

// ---------------- 引脚定义（按自制立体声模块的示例接线） ----------------
#define I2S_BCLK        25   // 位时钟   → 模块 BCLK
#define I2S_LRC         26   // 左右声道时钟 → 模块 LRC
#define I2S_DIN         33   // 数据     → 模块 DIN
#define STATUS_LED      18   // 状态灯，低电平点亮

#define LED_ON()   digitalWrite(STATUS_LED, LOW)   // 低电平点亮
#define LED_OFF()  digitalWrite(STATUS_LED, HIGH)  // 高电平熄灭

// ---------------- 音频参数 ----------------
#define SAMPLE_RATE      16000          // 采样率 16 kHz
#define AMPLITUDE_MAX    16000.0f       // 最大振幅（int16 满幅 32767，留余量避免削顶）
#define STEP_MS          500            // 音阶每段时长
#define FRAMES_PER_CHUNK 256            // 每次写入 I2S 的帧数（1 帧 = 左 + 右各 1 个样本）
#define FADE_IN_MS       16             // 淡入时长，避免“噗”声
#define TAIL_MS          120            // 每个事件末尾的静音，使相邻事件听感上分开

// 从左到右依次升高（让耳朵能听出“左边音高更低 / 右边音高更高”）
static const float STEP_FREQ[] = {261.63f, 293.66f, 329.63f, 349.23f, 392.00f, 440.00f, 493.88f, 523.25f};
static const int N_STEPS = sizeof(STEP_FREQ) / sizeof(STEP_FREQ[0]);

// 波形类型
enum Wave : uint8_t { WAVE_SINE, WAVE_SQUARE, WAVE_SILENCE };

static I2SClass i2s;
static bool g_swapLR = false;  // 交换左右声道

// ---------------- 工具函数 ----------------
// 频率 → 音名（A4 = 440Hz 为基准的十二平均律）
static const char *freqToName(float hz) {
    static char buf[8];
    static const char *names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    int midi = 69 + (int)lroundf(12.0f * log2f(hz / 440.0f));
    snprintf(buf, sizeof(buf), "%s%d", names[((midi % 12) + 12) % 12], midi / 12 - 1);
    return buf;
}

// 状态灯闪烁 n 次（约 120ms 一次），作为事件开始前的视觉提示
static void blink(int n) {
    for (int i = 0; i < n; i++) {
        LED_ON();
        delay(60);
        LED_OFF();
        delay(60);
    }
}

/*
 * 播放一个“事件”：左右声道分别使用指定频率 / 波形，持续 durMs。
 *   参数为 WAVE_SILENCE 的声道保持静音。
 *   总时长 = durMs + TAIL_MS（末尾静音）。
 */
static void playEvent(float freqL, Wave waveL, float freqR, Wave waveR, uint32_t durMs) {
    static int16_t buf[FRAMES_PER_CHUNK * 2];   // 交错排列：L, R, L, R ...
    const uint32_t totalFrames = (uint32_t)SAMPLE_RATE * (durMs + TAIL_MS) / 1000u;
    const uint32_t toneFrames = (uint32_t)SAMPLE_RATE * durMs / 1000u;
    const float stepL = 2.0f * M_PI * freqL / SAMPLE_RATE;   // 正弦相位增量
    const float stepR = 2.0f * M_PI * freqR / SAMPLE_RATE;
    float phaseL = 0.0f, phaseR = 0.0f;

    for (uint32_t done = 0; done < totalFrames; done += FRAMES_PER_CHUNK) {
        uint32_t n = totalFrames - done;
        if (n > FRAMES_PER_CHUNK) {
            n = FRAMES_PER_CHUNK;
        }
        for (uint32_t i = 0; i < n; i++) {
            uint32_t frame = done + i;
            // 包络：淡入 + 末尾静音（避免爆音）
            float env = 1.0f;
            if (frame >= toneFrames) {
                env = 0.0f;
            } else if (frame < (uint32_t)SAMPLE_RATE * FADE_IN_MS / 1000u) {
                env = (float)frame / ((float)SAMPLE_RATE * FADE_IN_MS / 1000.0f);
            }

            float vL = 0.0f, vR = 0.0f;
            if (waveL != WAVE_SILENCE && freqL > 0.0f) {
                vL = (waveL == WAVE_SQUARE) ? (sinf(phaseL) >= 0.0f ? 1.0f : -1.0f) : sinf(phaseL);
                phaseL += stepL;
                if (phaseL >= 2.0f * M_PI) {
                    phaseL -= 2.0f * M_PI;
                }
            }
            if (waveR != WAVE_SILENCE && freqR > 0.0f) {
                vR = (waveR == WAVE_SQUARE) ? (sinf(phaseR) >= 0.0f ? 1.0f : -1.0f) : sinf(phaseR);
                phaseR += stepR;
                if (phaseR >= 2.0f * M_PI) {
                    phaseR -= 2.0f * M_PI;
                }
            }

            int16_t sL = (int16_t)(vL * AMPLITUDE_MAX * env);
            int16_t sR = (int16_t)(vR * AMPLITUDE_MAX * env);
            buf[i * 2 + 0] = g_swapLR ? sR : sL;   // 交换选项
            buf[i * 2 + 1] = g_swapLR ? sL : sR;
        }

        const size_t bytes = n * 2 * sizeof(int16_t);
        const size_t written = i2s.write((const uint8_t *)buf, bytes);
        if (written != bytes) {
            Serial.printf("[error] I2S 写入失败: %u/%u 字节 (err=%d)\n", (unsigned)written, (unsigned)bytes, i2s.lastError());
            LED_OFF();
            return;
        }
    }
    LED_OFF();
}

// 静音播放（用于停下时的过渡）
static void playSilence(uint32_t ms) {
    playEvent(0, WAVE_SILENCE, 0, WAVE_SILENCE, ms);
}

// 两个喇叭同时播放同一频率
static void playBothNote(float hz, uint32_t ms) {
    playEvent(hz, WAVE_SINE, hz, WAVE_SINE, ms);
}

// 只在左侧（right=false）或右侧（right=true）播放
static void playOneSide(float hz, bool right, uint32_t ms) {
    if (right) {
        playEvent(0, WAVE_SILENCE, hz, WAVE_SINE, ms);
    } else {
        playEvent(hz, WAVE_SINE, 0, WAVE_SILENCE, ms);
    }
}

// ---------------- 测试流程 ----------------
enum Mode : uint8_t { MODE_ALL, MODE_LEFT, MODE_RIGHT, MODE_BOTH };

static void printBanner() {
    Serial.println();
    Serial.println("================================================");
    Serial.println(" MAX98357 I2S 功放模块 —— 双声道喇叭测试");
    Serial.printf(" 采样率 %d Hz, BCLK=GPIO%d LRC=GPIO%d DIN=GPIO%d\n", SAMPLE_RATE, I2S_BCLK, I2S_LRC, I2S_DIN);
    Serial.printf(" 声道交换: %s\n", g_swapLR ? "已开启 (L/R 互换)" : "关闭");
    Serial.println(" 命令: a=再来一轮  1=只测左  2=只测右  3=双声道");
    Serial.println("       i=交换左右声道  h=显示帮助");
    Serial.println("================================================");
}

// 左声道：C 大调上行音阶，右声道全程静音
static void runLeftStage() {
    Serial.println("\n>>> [左声道] 应只有左喇叭发声，右喇叭完全无声");
    blink(1);
    for (int i = 0; i < N_STEPS; i++) {
        Serial.printf("    L  %-3s %7.2f Hz\n", freqToName(STEP_FREQ[i]), STEP_FREQ[i]);
        playOneSide(STEP_FREQ[i], false, STEP_MS);
    }
}

// 右声道：C 大调上行音阶，左声道全程静音
static void runRightStage() {
    Serial.println("\n>>> [右声道] 应只有右喇叭发声，左喇叭完全无声");
    blink(2);
    for (int i = 0; i < N_STEPS; i++) {
        Serial.printf("    R  %-3s %7.2f Hz\n", freqToName(STEP_FREQ[i]), STEP_FREQ[i]);
        playOneSide(STEP_FREQ[i], true, STEP_MS);
    }
}

// 双声道：同时发声、声像分离、乒乓交替、同频叠加、方波
static void runBothStage() {
    Serial.println("\n>>> [双声道] 两个喇叭同时响");
    blink(4);

    Serial.println("    L+R C 大调音阶（两个喇叭同时）");
    for (int i = 0; i < N_STEPS; i++) {
        Serial.printf("    L+R %-3s %7.2f Hz\n", freqToName(STEP_FREQ[i]), STEP_FREQ[i]);
        playBothNote(STEP_FREQ[i], STEP_MS);
    }

    Serial.println("    声像分离：左 C4(262Hz) + 右 C5(523Hz) 同时播放 2 秒");
    playEvent(261.63f, WAVE_SINE, 523.25f, WAVE_SINE, 2000);

    Serial.print("    乒乓切换：L R L R L R L R （440Hz 左右交替）\n    ");
    for (int i = 0; i < 8; i++) {
        Serial.printf("%s ", (i % 2 == 0) ? "L" : "R");
        playOneSide(440.0f, (i % 2) == 1, 220);
    }
    Serial.println();

    Serial.println("    同频同相：两个喇叭同时播放 A4 440Hz（响度应大于单声道）");
    playBothNote(440.0f, 1500);

    Serial.println("    方波：两个喇叭同时播放 A4 440Hz 方波");
    playEvent(440.0f, WAVE_SQUARE, 440.0f, WAVE_SQUARE, 600);

    playSilence(60);
}

static void runAll() {
    Serial.println("\n================ 开始测试 ================");
    runLeftStage();
    runRightStage();
    runBothStage();
    Serial.println("\n================ 测试结束 ================");
    Serial.println("判定要点：");
    Serial.println("  1. 左 / 右阶段应分别只有对应喇叭发声，另一侧完全无声；");
    Serial.println("  2. 同频同相阶段两个喇叭都应发声，响度应比单侧更大；");
    Serial.println("  3. 若左右反了：输入 i 交换后，用 1 / 2 再确认；");
    Serial.println("  4. 若只有一侧响：检查该模块 SD 脚电平（左接 VIN、右接 GND）、");
    Serial.println("     喇叭接线（BTL 差分，两端都不接地）以及 VIN 供电。");
    printBanner();
}

// 单独测试某个模式
static void runMode(Mode m) {
    switch (m) {
        case MODE_LEFT:  runLeftStage();  break;
        case MODE_RIGHT: runRightStage(); break;
        case MODE_BOTH:  runBothStage();  break;
        default:         runAll();        return;
    }
    Serial.println(" 完成。命令: a=再来一轮 1=只测左 2=只测右 3=双声道 i=交换 h=帮助");
}

// 读取一条命令（串口已开启 send_on_enter，回车生效），超时返回 'a'
static char readCommand(uint32_t timeoutMs) {
    uint32_t t0 = millis();
    Serial.printf("\n[等待命令] %u 秒内输入 a / 1 / 2 / 3 / i / h（超时自动再跑一轮）\n", (unsigned)(timeoutMs / 1000));
    while (millis() - t0 < timeoutMs) {
        if (Serial.available()) {
            int c = Serial.read();
            if (c == '\n' || c == '\r' || c == ' ') {
                continue;
            }
            return (char)c;
        }
        delay(10);
    }
    return 'a';
}

// ---------------- 初始化与主循环 ----------------
void setup() {
    pinMode(STATUS_LED, OUTPUT);
    LED_ON();                     // 上电点亮状态灯，表示程序运行中
    Serial.begin(115200);
    delay(200);
    printBanner();

    i2s.setPins(I2S_BCLK, I2S_LRC, I2S_DIN);
    if (!i2s.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) {
        Serial.println("[error] I2S 初始化失败！请检查引脚配置与库版本。");
        while (true) {                // 快速闪烁表示初始化失败
            LED_ON();
            delay(100);
            LED_OFF();
            delay(100);
        }
    }
    Serial.println("I2S 初始化成功，开始第一轮测试……");
    playSilence(20);                  // 先推入一段静音，避免上电爆音
    runAll();
}

void loop() {
    char cmd = readCommand(4000);
    switch (cmd) {
        case '1': runMode(MODE_LEFT);  break;
        case '2': runMode(MODE_RIGHT); break;
        case '3': runMode(MODE_BOTH);  break;
        case 'i':
            g_swapLR = !g_swapLR;
            Serial.printf("\n>>> 左右声道已%s\n", g_swapLR ? "交换" : "恢复");
            break;
        case 'h': printBanner(); break;
        case 'a':
        default:  runAll();      break;
    }
}