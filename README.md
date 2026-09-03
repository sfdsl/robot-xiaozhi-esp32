# 小智 ESP32：离线命令词 + OneNET 环境监测联动

基于 [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 开源固件二次开发的 ESP32-S3 语音助手。在保留"你好小智"云端 AI 对话的同时，实现**纯本地离线命令词识别**与**本地语音合成播报**，并通过 OneNET 物联网平台与 STM32 环境监测设备双向联动。

> ⚠️ **注意**：仓库中 OneNET 产品 ID、AccessKey 等平台凭据均为占位符，使用前请在 `menuconfig` 中填入你自己的真实配置。官方原版说明见 [README_zh.md](README_zh.md) / [README_ja.md](README_ja.md)。

## 目录

- [二次开发说明](#二次开发说明)
- [功能特性](#功能特性)
- [使用示例](#使用示例)
- [系统架构](#系统架构)
- [硬件要求](#硬件要求)
- [快速开始](#快速开始)
- [项目结构](#项目结构)
- [文档](#文档)
- [常见问题](#常见问题)
- [技术栈](#技术栈)
- [许可证](#许可证)

## 二次开发说明（相对上游改动）

本仓库在 [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 官方固件基础上二次开发，核心增量如下：

1. **板卡适配** — 定制 `bread-compact-wifi-lcd` 板卡：支持 ST7789/GC9A01/ILI9341 三种 LCD 芯片（分辨率、偏移、镜像、颜色顺序可配置），完成 SPI 总线初始化、esp_lcd 面板驱动、PWM 背光调节
2. **离线命令词识别** — 基于 ESP-SR MultiNet 新增本地命令词"查询环境 / 打开设备 / 关闭设备"，与云端唤醒词在同一 AFE 音频流上并行检测互不抢占，空闲态响应 + 2 秒防抖
3. **本地语音合成** — 集成 esp-tts 中文播报；离线命令处理与 TTS 合成运行在独立 worker 任务（栈 12KB），网络阻塞不打断音频主循环
4. **OneNET 端云联动** — HMAC-SHA1 签名鉴权与物模型 HTTP API 封装，开发 MCP 工具（查询环境数据 / 远程控制设备），后台轮询传感器数据，高温 / 火焰异常自动本地语音告警
5. **构建脚本** — `scripts/build_default_assets.py` 一键打包语音模型、TTS 音色、命令词表进 assets 分区
6. **安全加固** — OneNET 产品 ID、AccessKey 等平台凭据统一替换为占位符，避免公开仓库泄露
7. **全套中文文档** — 新增 `docs/` 01-08 共 8 篇（说明 / 技术报告 / 接线图 / OneNET 接入 / 命令词 / 核心代码 / 面经 / 桥接）

## 功能特性

- **离线命令词** — 本地 MultiNet 识别"查询环境 / 打开设备 / 关闭设备"，无需联网、无需唤醒
- **本地语音合成** — esp-tts 中文播报（小乐音色），音色数据打包进 assets 分区
- **OneNET 联动** — 与 STM32 环境监测设备（温湿度/火焰/震动）双向联动
- **云端对话共存** — "你好小智"唤醒 + 云端 AI 对话与离线命令并行互不干扰
- **主动告警** — 高温/火焰/震动异常自动语音告警
- **128x128 LCD** — ST7789 彩色屏幕，状态显示与表情动画

## 使用示例

| 你说 | 设备行为 |
| --- | --- |
| "查询环境" | 播报："当前温度 26 度，湿度 60%。未检测到火焰。" |
| "打开设备" | 播报："好的，已打开风扇"，STM32 继电器闭合 |
| "关闭设备" | 播报："好的，已关闭风扇"，STM32 继电器断开 |
| "你好小智，今天天气怎么样？" | 唤醒并进入云端 AI 对话 |

## 系统架构

```
麦克风(I2S 16kHz) ─▶ AFE(WakeNet 唤醒词) ─▶ "你好小智" → 云端对话
                         │ 音频帧
                         ▼
              MultiNet 命令词(mn7_cn) ─▶ 命令回调 ─▶ OneNET HTTP
                         │
                         ▼
                esp-tts 本地合成 ─▶ 重采样 ─▶ I2S 输出
```

核心设计：唤醒词与命令词在**同一 AFE 输出上并行检测**，互不抢占；命令仅在设备空闲状态响应，2 秒防抖；OneNET 请求与 TTS 合成运行在独立 worker 任务，不阻塞主循环。

## 硬件要求

| 组件 | 型号/说明 |
|------|-----------|
| 主控 | ESP32-S3（bread-compact-wifi-lcd 128x128 变体） |
| 显示屏 | ST7789 128x128 LCD |
| 音频 | I2S 麦克风 + 功放喇叭 |
| 联动设备 | STM32 环境监测设备（经 OneNET 接入） |

## 快速开始

### 1. 环境要求

- ESP-IDF v6.0.2（ESP32-S3）
- Python 3（构建脚本）
- 硬件：ESP32-S3 面包板开发板 + ST7789 LCD + I2S 麦克风 + 功放喇叭

### 2. 构建

配置 IDF 环境后执行：

```sh
python scripts/build.py bread-compact-wifi-lcd --name bread-compact-wifi-lcd-128x128
```

### 3. 烧录

> ⚠️ 分段烧录，切勿使用 merged 全量镜像——会擦除 NVS 丢失 WiFi 配置。

```sh
python -m esptool --chip esp32s3 -p COM5 -b 460800 --before default-reset --after hard-reset write-flash \
  --flash-mode dio --flash-size 16MB --flash-freq 80m \
  0x0 build\bootloader\bootloader.bin \
  0x8000 build\partition_table\partition-table.bin \
  0xd000 build\ota_data_initial.bin \
  0x20000 build\xiaozhi.bin \
  0x800000 build\generated_assets.bin
```

### 4. 配置

首次使用需在 `menuconfig` 中配置：

| 配置项 | 说明 |
| --- | --- |
| `CONFIG_USE_OFFLINE_COMMANDS` | 离线命令词总开关 |
| `CONFIG_OFFLINE_COMMANDS` | 命令词表（拼音、文本、action） |
| `CONFIG_OFFLINE_COMMAND_THRESHOLD` | 检测阈值（0.01-0.99） |
| `CONFIG_ONENET_ENABLED` | OneNET STM32 联动总开关 |
| `CONFIG_ONENET_PRODUCT_ID` | OneNET 产品 ID（需替换） |
| `CONFIG_ONENET_ACCESS_KEY` | OneNET AccessKey（需替换，勿公开） |

## 项目结构

```
main/
├── application.cc            # 状态机、命令分发、TTS 入口
├── audio/
│   ├── engines/              # AFE 音频引擎（唤醒词 + 命令词并行）
│   ├── wake_words/           # 命令词检测器（防抖/回调）
│   ├── tts_player.cc         # 本地 TTS 合成播放
│   └── audio_service.cc      # 播放队列、重采样
├── boards/
│   ├── common/onenet_device.h  # OneNET 签名鉴权/物模型
│   └── bread-compact-wifi-lcd/ # 板卡适配 + 离线命令处理器
└── Kconfig.projbuild         # 离线命令词 / OneNET 配置
scripts/
└── build_default_assets.py   # 模型 + 音色 + 命令表打包
docs/                         # 全套中文文档
```

## 文档

| 序号 | 文档 | 说明 |
| --- | --- | --- |
| 01 | [项目说明文档](docs/01-项目说明文档.md) | 背景、功能、技术架构总览（入门先看） |
| 02 | [项目技术报告](docs/02-项目技术报告.md) | 方案、实现、测试与经验总结 |
| 03 | [硬件接线图与引脚分配](docs/03-硬件接线图与引脚分配.md) | 接线图、引脚表、安全注意 |
| 04 | [OneNET 重新接入指南](docs/04-OneNET重新接入指南.md) | 平台创建产品到接入完整步骤 |
| 05 | [离线命令词功能文档](docs/05-离线命令词功能文档.md) | 命令词实现细节与扩展指南 |
| 06 | [核心代码片段](docs/06-核心代码片段.md) | 关键代码与逐段讲解 |
| 07 | [嵌入式软件工程师面经](docs/07-嵌入式软件工程师面经.md) | 求职面试高频题与项目深挖 |
| 08 | [OneNET × STM32 桥接](docs/onenet-stm32-bridge.md) | 桥接细节与故障排查 |

## 常见问题

**Q1: 离线命令词不识别？**
检查 `CONFIG_USE_OFFLINE_COMMANDS=y` 且 MultiNet 模型已打包进 assets 分区（`CONFIG_SR_MN_CN_MULTINET7_QUANT=y`），必要时调低 `CONFIG_OFFLINE_COMMAND_THRESHOLD` 阈值。

**Q2: OneNET 联动报鉴权失败？**
确认 `CONFIG_ONENET_ACCESS_KEY`、`CONFIG_ONENET_PRODUCT_ID` 已填入正确值；OneNET Token 带过期时间，若设备系统时钟未同步（无 SNTP/OTA）会导致 Token 被判定过期，桥接会自动走 NTP 同步。

**Q3: 烧录后 WiFi 配置丢失？**
使用了 merged 全量镜像会擦除 NVS 分区，请按上文分段烧录。

**Q4: 语音告警不响？**
确认 TTS 音色数据（约 2.94MB）+ 语音模型已写入 assets 分区（分区 8MB，占约 6.52MB），并检查喇叭功放接线。

**Q5: 修改命令词后不生效？**
命令词表在 `CONFIG_OFFLINE_COMMANDS` 中配置，修改后需重新执行 `scripts/build_default_assets.py` 打包并重新烧录。

## 技术栈

| 层级 | 技术 |
|------|------|
| 主控 | ESP32-S3 |
| 固件框架 | ESP-IDF v6.0.2（基于 xiaozhi-esp32 二次开发） |
| 语音识别 | ESP-SR（WakeNet 唤醒 + MultiNet 离线命令词） |
| 语音合成 | esp-tts 本地中文合成 |
| 云平台 | OneNET（MQTT/HTTP 物模型） |
| 联动设备 | STM32 环境监测设备 |
| 显示 | ST7789 128x128 LCD |

## 许可证

本项目基于 [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 开源固件二次开发，遵循 **MIT License**（详见 [LICENSE](LICENSE)）。
