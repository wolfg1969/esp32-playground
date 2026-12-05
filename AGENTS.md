# AGENTS.md

本文件为在此仓库中工作的 AI 编码代理提供指导。

## 项目概述

这是一个**学习 ESP32 的项目仓库**（ESP32 playground）。开发板是**自制的 ESP32 开发板**，
所有固件程序均为 **AI 编写**。自制开发板是从 0 开始制作，制作方法来源于视频教程：

- [ESP32 开发板制作教程](https://www.youtube.com/watch?v=S_p0YV-JlfU)

## 目录结构

每个子目录是一个独立的 PlatformIO 项目：

| 目录 | 内容 |
|------|------|
| `esp32_blink/` | LED 闪烁入门实验 |
| `esp32_eeprom_backup/` | 24C02 EEPROM 备份程序 |
| `esp32_max98357/` | 自制 MAX98357A 立体声模块测试（I2S 双喇叭） |
| `esp32_oled096/` | 0.96 英寸 OLED 显示屏实验 |
| `esp32_pms5003/` | PMS5003 激光粉尘传感器测试 |
| `esp32_reed_switch/` | 干簧管（磁控开关）实验 |

## 技术栈

- **开发板**：自制 ESP32 开发板（ESP32-DevKitC 兼容）
- **框架**：PlatformIO + Arduino 框架
- **芯片**：ESP32

## 开发板约定

- **状态灯**：GPIO18，**低电平点亮**（LED 阳极接 VCC、阴极经限流电阻接 GPIO18）。
  所有子项目如需使用状态指示灯，一律使用 GPIO18 且遵循低电平点亮的约定。

## 目录布局约定

- 每个子项目包含 `platformio.ini`（PlatformIO 配置）和 `src/main.cpp`（主程序）。
- 新增实验时，请在仓库根目录新建一个以 `esp32_` 为前缀的子目录，并遵循上述布局。
- 在根目录 `README.md` 的“项目结构”表格中登记新实验。

## 开发命令

进入对应子目录后：

```bash
pio run -t upload -t monitor   # 编译、烧录并打开串口监视器
```

> 注意：当前 PlatformIO 配置使用 `/dev/ttyUSB0` 作为烧录与监视端口。

## 代码约定

- 使用 C++（`.cpp` 文件），遵循 Arduino 框架风格。
- 新固件程序由 AI 编写，保持注释清晰、结构简洁，便于学习理解。
- 硬件接线、引脚说明等补充信息写入对应子目录的 `README.md`。

## 许可证

本项目采用 [WTFPL（Do What The Fuck You Want To Public License）](LICENSE)。
新增代码默认同样遵循 WTFPL 许可证。
