# 小智 ESP32-S3：语音控制小车

基于 [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 二次开发的 ESP32-S3 语音小车控制固件。

保留“你好小智”云端 AI 对话，同时支持**纯本地离线命令词**，并通过 **UART 串口**或 **MQTT** 把控制指令发送给 RK3588 小车。云端大模型也可以通过 MCP 工具直接控制小车。

> 仓库中的 MQTT 密码默认为空，使用前请在 `menuconfig` 本地填写，不要提交真实凭据。
> 当前 MQTT 使用 `1883` 明文端口，仅适用于实验/局域网环境，生产环境应改为 TLS。

---

## 目录

- [功能特性](#功能特性)
- [语音控制示例](#语音控制示例)
- [系统架构](#系统架构)
- [硬件要求](#硬件要求)
- [通信方式](#通信方式)
- [快速开始](#快速开始)
- [MQTT 配置](#mqtt-配置)
- [项目结构](#项目结构)
- [文档](#文档)
- [常见问题](#常见问题)
- [技术栈](#技术栈)
- [许可证](#许可证)

---

## 功能特性

- **云端对话** — WakeNet `wn9_nihaoxiaozhi_tts`，说“你好小智”进入云端 AI 对话
- **离线命令词** — MultiNet `mn7_cn` 本地识别 9 条小车控制指令，无需联网、无需唤醒
- **双传输可选** — 编译期在 UART2 NDJSON 与 MQTT 之间二选一
- **云端自然语言控制** — 通过 MCP 工具 `car.stop` / `car.move` / `car.go_home` / `car.goto_place` / `car.patrol` 控制小车
- **MQTT 回执与在线状态** — 订阅 `result` 匹配 `req_id`，订阅 `presence` 判断小车是否在线
- **seq 持久化** — MQTT 的 `seq` 存入 NVS，重启后继续递增，避免被桥接层当成旧消息丢弃
- **OLED 显示** — SSD1306 128x32（默认）/ 128x64
- **按键操作** — BOOT、触摸、音量加/减

---

## 语音控制示例

| 你说 | 链路 | 行为 |
| --- | --- | --- |
| 你好小智，向前走一点 | 云端 | 大模型调用 `car.move`，前进 1 秒 |
| 你好小智，去充电位 | 云端 | 大模型调用 `car.goto_place` |
| 你好小智，停车 | 云端 | 大模型调用 `car.stop` |
| 停止 | 离线 | 立即停车，最高优先级 |
| 前进 / 后退 | 离线 | 前进/后退 1 秒 |
| 左转 / 右转 | 离线 | 原地转 90° |
| 回原点 | 离线 | 回建图原点 |
| 去充电位 | 离线 | 去地点表中的“充电位” |
| 开始巡逻 / 停止巡逻 | 离线 | 开始/停止巡逻 |

> 离线命令只在设备空闲状态响应，同一命令 2 秒内不重复触发。

---

## 系统架构

```text
麦克风(I2S 16kHz)
      │
      ▼
AFE ──┬── WakeNet "你好小智" ──▶ 云端 AI 对话
      │
      └── MultiNet mn7_cn ──▶ RobotController
                                  │
云端大模型 ── MCP car.* ──────────┤
                                  ▼
                         RobotLink（编译期二选一）
                         ├── UartRobotLink  → UART2 115200 NDJSON → RK3588
                         └── MqttRobotLink  → MQTT robot/car01/*  → RK3588
```

核心设计：

- 唤醒词与离线命令词在**同一 AFE 输出上并行检测**，互不抢占
- `RobotController` 只负责 MCP 工具和命令映射，具体传输由 `RobotLink` 实现
- MCP 工具回调运行在主任务，只做非阻塞发送；执行结果通过 `result` 异步回调
- `stop` 始终是最高优先级，但物理停止按钮/断电手段必须保留

---

## 硬件要求

| 组件 | 说明 |
| --- | --- |
| 主控 | ESP32-S3，16MB Flash，需要 PSRAM |
| 显示 | SSD1306 128x32（默认）或 128x64 OLED，I2C |
| 音频 | I2S 麦克风 + 功放喇叭 |
| 按键 | BOOT、触摸、音量加/减 |
| 被控设备 | RK3588 小车（UART 或 MQTT 接入） |

主要引脚（完整定义见 [`config.h`](main/boards/my-custom-board/config.h)）：

| 功能 | GPIO |
| --- | --- |
| 麦克风 WS / SCK / DIN | 4 / 5 / 6 |
| 喇叭 DOUT / BCLK / LRCK | 7 / 15 / 16 |
| OLED SDA / SCL | 41 / 42 |
| 小车 UART TX / RX | 19 / 20 |
| UART 通道 MUX INH / A / B | 8 / 13 / 14 |
| BOOT / 触摸 / 音量加 / 音量减 | 0 / 47 / 40 / 39 |

UART 接线：

```text
ESP32-S3 GPIO19 (TX) ──▶ RK3588 RX
ESP32-S3 GPIO20 (RX) ◀── RK3588 TX
ESP32-S3 GND         ─── RK3588 GND
```

115200 8N1，无流控；不要把调试日志和小车协议放在同一条 UART 上。

---

## 通信方式

| 方式 | 适用场景 | 依赖 | 配置 |
| --- | --- | --- | --- |
| UART | 离线、无 WiFi、要求最稳 | 只需 UART 线 | `ROBOT_LINK_USE_MQTT=n` |
| MQTT | 需要跨网络/远程控制 | WiFi + Broker | `ROBOT_LINK_USE_MQTT=y` |

传输在编译期选择，固件只包含选中的实现。

### UART

- UTF-8 NDJSON，一行一条 JSON，`\n` 结尾，单条 ≤512 字节
- `stop` 可以不带 `req_id`，其他命令必须带

```json
{"intent":"forward","args":{"duration":1},"req_id":"esp32-0001"}
{"intent":"stop"}
```

### MQTT

- 话题：`<prefix>/task`、`<prefix>/result`、`<prefix>/presence`
- 发布 `action=intent`，`args.intent` 为 `forward/back/left/right/home/goto_place/patrol_start/patrol_stop`
- `seq` 存 NVS，`req_id` 为 `<dev>-<seq>`
- 第一版不处理 telemetry、manual、TLS

详细协议见 [ESP32S3_MQTT通信协议.md](docs/ESP32S3语音控制小车_改造相关文档/ESP32S3_MQTT通信协议.md)。

---

## 快速开始

### 1. 环境

项目当前使用 **ESP-IDF v6.0.1**：

```sh
unset IDF_PATH IDF_PYTHON_ENV_PATH
source /home/vi3/.espressif/v6.0.1/esp-idf/export.sh
cd /home/vi3/AICode/robot-xiaozhi-esp32
```

> 必须用 `python3` 运行构建脚本，避免 `python` / `python3` 解释器路径不一致。

### 2. 编译

串口版（默认）：

```sh
python3 scripts/build.py my-custom-board --name my-custom-board
```

MQTT 版：

```sh
python3 scripts/build.py my-custom-board --name my-custom-board-mqtt
```

128x64 显示版：

```sh
python3 scripts/build.py my-custom-board --name my-custom-board-128x64
```

MQTT 密码默认为空，`build.py` 之后需要手动填：

```sh
python3 "$IDF_PATH/tools/idf.py" menuconfig
```

```text
XiaoZhi Configuration → Robot Car Link → MQTT password
```

再执行：

```sh
python3 "$IDF_PATH/tools/idf.py" build
```

> `build.py` 每次都会重新生成 `sdkconfig`，会清空 menuconfig 中填写的密码。填完密码后不要再跑 `build.py`。

### 3. 烧录

Flash 为 16MB，assets 分区 8MB。推荐分段烧录：

```sh
cd build
python3 -m esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  --before default_reset --after hard_reset write_flash @flash_args
```

- 端口按实际修改：`/dev/ttyACM0`（USB）或 `/dev/ttyUSB0`
- **不要用 merged 全量镜像**，会擦除 NVS，丢失 WiFi 配置
- 命令词表在 assets 分区，修改命令词后必须重烧 `generated_assets.bin`

### 4. 修改离线命令

命令表在 [`main/boards/my-custom-board/config.json`](main/boards/my-custom-board/config.json)：

```text
拼音(音节空格分隔),中文文本,action;...
```

例如：

```json
"CONFIG_OFFLINE_COMMANDS=\"ting zhi,停止,stop;qian jin,前进,forward;...\""
```

修改后必须重新执行 `scripts/build.py`，否则 `sdkconfig` 不会更新：

```sh
grep "CONFIG_OFFLINE_COMMANDS=" sdkconfig
```

确认新命令表后再重烧 app 和 assets。

---

## MQTT 配置

Kconfig 菜单：`XiaoZhi Configuration → Robot Car Link`

| 选项 | 默认值 | 说明 |
| --- | --- | --- |
| `ROBOT_LINK_USE_MQTT` | n | 打开后走 MQTT，关闭走 UART |
| `ROBOT_MQTT_BROKER` | `42.192.211.136` | Broker 地址 |
| `ROBOT_MQTT_PORT` | `1883` | 测试环境明文端口 |
| `ROBOT_MQTT_USERNAME` | `robot_esp32s3` | MQTT 用户名 |
| `ROBOT_MQTT_PASSWORD` | 空 | 本地 menuconfig 填写 |
| `ROBOT_MQTT_CLIENT_ID` | `esp32s3-car01` | 必须全局唯一 |
| `ROBOT_MQTT_DEVICE_ID` | `esp32s3-car01` | 协议中的 `dev` 字段 |
| `ROBOT_MQTT_TOPIC_PREFIX` | `robot/car01` | 话题前缀 |

---

## 项目结构

```text
main/
├── application.cc                 # 主事件循环、协议生命周期
├── audio/
│   ├── engines/afe_audio_engine.cc # AFE + WakeNet + 离线命令并行
│   └── wake_words/                 # MultiNet 命令词检测
├── boards/my-custom-board/
│   ├── compact_wifi_board.cc       # 板卡初始化、显示、按键
│   ├── config.h                    # 引脚与显示配置
│   ├── config.json                 # 构建变体
│   └── README.md                   # 板卡使用说明
├── task/
│   ├── robot_link.h                # UART/MQTT 抽象接口
│   ├── robot_link_uart.h           # UART 实现
│   ├── robot_link_mqtt.h/.cc       # MQTT 实现
│   ├── robot_controller.h          # MCP 工具 + 离线命令
│   ├── uart2.h/.cc                 # UART2 驱动与 NDJSON 解析
│   └── uart_controller.h           # 兼容头
└── mcp_server.cc                   # MCP 工具注册与分发

scripts/
└── build_default_assets.py         # 打包唤醒词、MultiNet、TTS 音色
```

---

## 文档

| 文档 | 说明 |
| --- | --- |
| [板卡使用说明](main/boards/my-custom-board/README.md) | 引脚、编译、烧录、配置、FAQ |
| [语音控制小车方案](docs/ESP32S3语音控制小车_改造相关文档/ESP32S3语音控制小车方案.md) | 整体方案 |
| [离线控制命令（UART）](docs/ESP32S3语音控制小车_改造相关文档/ESP32S3_离线控制命令.md) | UART 协议、接线、联调 |
| [MQTT 通信协议](docs/ESP32S3语音控制小车_改造相关文档/ESP32S3_MQTT通信协议.md) | MQTT 话题、字段、seq、回执 |
| [MCP 工具描述编写经验](docs/ESP32S3语音控制小车_改造相关文档/ESP32S3_MCP工具描述编写经验.md) | 如何给大模型写工具说明 |
| [离线命令词功能文档](docs/05-离线命令词功能文档.md) | MultiNet 实现细节 |
| [ESP-IDF 开发环境使用指南](docs/ESP-IDF开发环境使用指南.md) | 多版本 IDF 切换 |

`docs/01-07` 与 `docs/onenet-stm32-bridge.md` 保留了早期 OneNET/STM32 环境监测改造的文档，仅作历史参考，不是当前项目的主链路。

---

## 常见问题

**Q1：离线命令词不识别？**

- 确认 `CONFIG_USE_OFFLINE_COMMANDS=y`、`CONFIG_SR_MN_CN_MULTINET7_QUANT=y`
- 确认 `build/generated_assets.bin` 达到 MB 级（含 MultiNet 模型和 TTS 音色）
- 确认重烧了 assets 分区
- 必要时调低 `CONFIG_OFFLINE_COMMAND_THRESHOLD`（默认 20）

**Q2：“你好小智”不能唤醒？**

启动日志应出现：

```text
AfeAudioEngine: Initialized FD AFE, detector: WakeNet
AfeAudioEngine: Offline command detector initialized (MultiNet: mn7_cn)
```

如果显示 `detector: MultiNet`，说明 WakeNet 被离线模型抢占，检查 `afe_audio_engine.cc` 中的唤醒模式条件。

**Q3：MQTT 连不上？**

- 确认 `ROBOT_LINK_USE_MQTT=y`
- 确认 WiFi 已连接
- 确认 Broker、端口、用户名、密码正确
- 确认 `CLIENT_ID` 没有和其他设备冲突

**Q4：修改命令词后不生效？**

`config.json` 不会自动写入 `sdkconfig`，必须重新执行 `scripts/build.py`，并重烧 `generated_assets.bin`。

**Q5：切换 ESP-IDF 版本后编译报 bootloader CMake cache 错误？**

```sh
idf.py fullclean
```

然后重新构建。

**Q6：`idf.py` 报 python / python3 路径不一致？**

统一使用：

```sh
python3 "$IDF_PATH/tools/idf.py" build
python3 "$IDF_PATH/tools/idf.py" -p /dev/ttyACM0 flash monitor
```

---

## 技术栈

| 层级 | 技术 |
| --- | --- |
| 主控 | ESP32-S3（16MB Flash + PSRAM） |
| 固件框架 | ESP-IDF v6.0.1 |
| 语音识别 | ESP-SR：WakeNet 唤醒 + MultiNet 离线命令词 |
| 云端对话 | xiaozhi-esp32 协议 |
| 设备控制 | UART2 NDJSON / MQTT |
| 工具调用 | MCP (`car.*`) |
| 显示 | SSD1306 OLED，I2C |

---

## 许可证

本项目基于 [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 二次开发，遵循 **MIT License**（详见 [LICENSE](LICENSE)）。

上游说明见 [README_zh.md](README_zh.md) / [README_ja.md](README_ja.md)。
