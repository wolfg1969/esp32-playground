# ESP32 Playground

这是一个用来**学习 ESP32** 的项目仓库。开发板是**自制的 ESP32 开发板**，所有实验/练习成果都放在这里。

自制开发板是从 0 开始制作，制作方法来源于以下视频教程：

- [ESP32 开发板制作教程](https://www.youtube.com/watch?v=S_p0YV-JlfU)

> **固件程序均为 AI 编写。**

## 项目结构

| 目录 | 说明 |
|------|------|
| [`esp32_blink`](esp32_blink) | LED 闪烁入门实验 |
| [`esp32_eeprom_backup`](esp32_eeprom_backup) | 24C02 EEPROM 备份程序（读取并备份 I2C EEPROM 数据） |
| [`esp32_max98357`](esp32_max98357) | 自制 MAX98357A 立体声模块测试（I2S，测试左右两个喇叭） |
| [`esp32_oled096`](esp32_oled096) | 0.96 英寸 OLED 显示屏实验 |
| [`esp32_pms5003`](esp32_pms5003) | PMS5003 激光粉尘传感器测试 |
| [`esp32_reed_switch`](esp32_reed_switch) | 干簧管（磁控开关）实验 |

## 开发环境

- **开发板**：自制 ESP32 开发板（ESP32-DevKitC 兼容）
- **框架**：[PlatformIO](https://platformio.org/) + Arduino 框架
- **芯片**：ESP32

## 快速开始

每个子目录都是一个独立的 PlatformIO 项目，进入对应目录即可编译烧录，例如：

```bash
cd esp32_blink
pio run -t upload -t monitor
```

## 许可证

本项目采用 [WTFPL（Do What The Fuck You Want To Public License）](LICENSE)，你可以对本项目代码做任何你想做的事。
