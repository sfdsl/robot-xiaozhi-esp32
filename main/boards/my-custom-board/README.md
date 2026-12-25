# my-custom-board 使用说明

ESP32-S3 语音小车控制板：保留“你好小智”云端对话，支持离线命令词，通过 **UART** 或 **MQTT** 控制 RK3588 小车。

---

## 1. 功能概览

| 功能 | 说明 |
|---|---|
| 云端对话 | WakeNet `wn9_nihaoxiaozhi_tts`，唤醒“你好小智” |
| 离线命令词 | MultiNet `mn7_cn`，9 条固定命令，本地识别 |
| 小车控制 | UART2 NDJSON 或 MQTT，编译期二选一 |
| MCP 工具 | 云端大模型可调用 `car.*` 工具控制小车 |
| 显示 | SSD1306 128x32（默认）/ 128x64 / SH1106 |
| 音频 | I2S 麦克风 + 功放喇叭 |
| 按键 | BOOT、触摸、音量加/减 |

---

## 2. 硬件与引脚

引脚定义在 [`config.h`](config.h)：

| 功能 | GPIO |
|---|---|
| 麦克风 WS / SCK / DIN | 4 / 5 / 6 |
| 喇叭 DOUT / BCLK / LRCK | 7 / 15 / 16 |
| OLED SDA / SCL | 41 / 42 |
| BOOT 按键 | 0 |
| 触摸按键 | 47 |
| 音量加 / 减 | 40 / 39 |
| 板载 LED | 48 |
| 测试灯 | 18 |
| **小车 UART TX / RX** | **19 / 20** |
| UART 通道选择 MUX INH / A / B | 8 / 13 / 14 |

### UART 接线（UART 模式）

```text
ESP32-S3 GPIO19 (TX) ──▶ RK3588 RX
ESP32-S3 GPIO20 (RX) ◀── RK3588 TX
ESP32-S3 GND         ─── RK3588 GND
```

- 电平 3.3V TTL，115200 8N1，无流控
- 板间直连 < 1m
- 不要把 ESP32 调试日志和协议放在同一条 UART 上

> 当前 `uart2.cc` 保留了板载模拟开关初始化（GPIO8/13/14，A=1、B=1）。如果 RK3588 不是接在这个通道，需要改 `select_io_init()`。

---

## 3. 编译变体

[`config.json`](config.json) 定义了三个变体：

| 变体 | 传输 | 离线命令 | 显示 |
|---|---|---|---|
| `my-custom-board` | UART | 是 | SSD1306 128x32 |
| `my-custom-board-mqtt` | MQTT | 是 | SSD1306 128x32 |
| `my-custom-board-128x64` | MQTT | 是 | SSD1306 128x64 |

编译前先加载 ESP-IDF **v6.0.1**：

```sh
unset IDF_PATH IDF_PYTHON_ENV_PATH
source /home/vi3/.espressif/v6.0.1/esp-idf/export.sh
cd /home/vi3/AICode/robot-xiaozhi-esp32
```

> 必须用 `python3` 运行构建脚本，否则可能遇到 `python` / `python3` 解释器路径检查错误。

### 串口版

```sh
python3 scripts/build.py my-custom-board --name my-custom-board
```

### MQTT 版

```sh
python3 scripts/build.py my-custom-board --name my-custom-board-mqtt
```

MQTT 密码默认是空的，构建后手动填入：

```sh
python3 "$IDF_PATH/tools/idf.py" menuconfig
```

路径：

```text
XiaoZhi Configuration → Robot Car Link → MQTT password
```

> 如果直接用 `idf.py menuconfig` 遇到 `python` / `python3` 路径不一致，使用上面的 `python3 "$IDF_PATH/tools/idf.py"` 形式。

填完再编译：

```sh
python3 "$IDF_PATH/tools/idf.py" build
```

> `scripts/build.py` 每次都会重新生成 `sdkconfig`，会清空 menuconfig 里填的密码。密码填完后不要再跑 `build.py`，直接 `idf.py build`。

### 128x64 显示版

```sh
python3 scripts/build.py my-custom-board --name my-custom-board-128x64
```

`my-custom-board-128x64` 同样启用了离线命令和 MQTT，只是把 OLED 换成 128x64。当前构建目录使用的就是这个变体。

---

## 4. 烧录

Flash 为 16MB，分区表 `partitions/v2/16m.csv`：

| 分区 | 地址 | 大小 |
|---|---|---|
| bootloader | 0x0 | — |
| partition-table | 0x8000 | — |
| otadata | 0xd000 | — |
| app (ota_0) | 0x20000 | 4MB |
| assets | 0x800000 | 8MB |

推荐使用 `build/flash_args` 分段烧录：

```sh
cd build
python3 -m esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  --before default_reset --after hard_reset write_flash @flash_args
```

或显式写：

```sh
python3 -m esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  --before default_reset --after hard_reset write-flash \
  --flash-mode dio --flash-size 16MB --flash-freq 80m \
  0x0 build/bootloader/bootloader.bin \
  0x8000 build/partition_table/partition-table.bin \
  0xd000 build/ota_data_initial.bin \
  0x20000 build/xiaozhi.bin \
  0x800000 build/generated_assets.bin
```

- 端口按实际修改：`/dev/ttyACM0`（USB）或 `/dev/ttyUSB0`
- **不要用 merged 全量镜像**，会擦除 NVS，丢失 WiFi 配置
- 命令词表在 assets 分区，改了命令表必须重烧 `generated_assets.bin`

---

## 5. 语音命令

离线命令词在 `config.json` 的 `CONFIG_OFFLINE_COMMANDS` 中定义，格式：

```text
拼音(音节用空格分隔),中文文本,action;...
```

当前命令：

| 说法 | action | 行为 |
|---|---|---|
| 停止 | `stop` | 立即停车，最高优先级 |
| 前进 | `forward` | 前进 1 秒 |
| 后退 | `back` | 后退 1 秒 |
| 左转 | `left` | 左转 90° |
| 右转 | `right` | 右转 90° |
| 回原点 | `home` | 回建图原点 |
| 去充电位 | `goto_place` | 去地点表中的“充电位” |
| 开始巡逻 | `patrol_start` | 开始巡逻 |
| 停止巡逻 | `patrol_stop` | 停止巡逻 |

云端对话中也可以直接说“向前走一点”“回原点”“去充电位”等，由大模型选择对应的 `car.*` MCP 工具。

> 离线命令只在设备空闲状态响应；同一命令 2 秒内不重复触发。

### 修改命令词

1. 修改 `config.json` 的 `CONFIG_OFFLINE_COMMANDS`
2. 重新执行 `python3 scripts/build.py ...`
3. 确认 `sdkconfig` 中的值已更新：

```sh
grep "CONFIG_OFFLINE_COMMANDS=" sdkconfig
```

4. 重烧 app 和 assets

---

## 6. UART 协议

UTF-8 NDJSON，一行一条 JSON，`\n` 结尾，单条 ≤512 字节。

```json
{"intent":"forward","args":{"duration":1.5},"req_id":"esp32-0001"}
{"intent":"stop"}
```

- `stop` 可以不带 `req_id`
- 其他命令必须带 `req_id`
- 小车回执：

```json
{"ack":"esp32-0001","ok":true,"msg":"已执行"}
```

ESP32 侧由 `uart_event_task` 按行解析，`req_id` 匹配后回调；失败会显示提示。

---

## 7. MQTT 配置

Kconfig 菜单：`XiaoZhi Configuration → Robot Car Link`

| 选项 | 默认值 | 说明 |
|---|---|---|
| `ROBOT_LINK_USE_MQTT` | n | 打开后走 MQTT，关闭走 UART |
| `ROBOT_MQTT_BROKER` | `42.192.211.136` | Broker 地址 |
| `ROBOT_MQTT_PORT` | `1883` | 当前测试环境为明文端口 |
| `ROBOT_MQTT_USERNAME` | `robot_esp32s3` | MQTT 用户名 |
| `ROBOT_MQTT_PASSWORD` | 空 | 本地 menuconfig 填写，不要提交 |
| `ROBOT_MQTT_CLIENT_ID` | `esp32s3-car01` | 必须全局唯一 |
| `ROBOT_MQTT_DEVICE_ID` | `esp32s3-car01` | 协议里的 `dev` 字段 |
| `ROBOT_MQTT_TOPIC_PREFIX` | `robot/car01` | 话题前缀 |

话题：

```text
<prefix>/task       ESP32 → 小车（QoS 1）
<prefix>/result     小车 → ESP32（QoS 1）
<prefix>/presence   小车 → ESP32（retained）
```

第一版只处理 `result` 和 `presence`，不处理 telemetry、manual、TLS。

`seq` 会持久化到 NVS（namespace `robot_mqtt`，key `seq`），重启后继续递增。

---

## 8. MCP 工具

云端大模型可用：

| 工具 | 参数 | 用途 |
|---|---|---|
| `car.stop` | 无 | 立即停车 |
| `car.move` | `intent`、`duration`、`angle` | 前进/后退/左转/右转 |
| `car.go_home` | 无 | 回原点 |
| `car.goto_place` | `name` | 去地点表地点 |
| `car.patrol` | `start` | 开始/停止巡逻 |

工具回调运行在主任务，只做发送；执行结果通过 UART/MQTT 回执异步处理，失败时在屏幕显示提示。

---

## 9. 常见问题

**Q1：离线命令词不识别？**

- 确认 `sdkconfig`：

```sh
grep -E "CONFIG_USE_OFFLINE_COMMANDS|CONFIG_SR_MN_CN_MULTINET7_QUANT" sdkconfig
```

应为 `=y`。

- 确认 `build/generated_assets.bin` 达到 MB 级（含 MultiNet 模型和 TTS 音色）
- 确认重烧了 assets 分区
- 必要时调低 `CONFIG_OFFLINE_COMMAND_THRESHOLD`（默认 20）

**Q2：“你好小智”不能唤醒？**

启动日志应出现：

```text
AfeAudioEngine: Initialized FD AFE, detector: WakeNet
AfeAudioEngine: Offline command detector initialized (MultiNet: mn7_cn)
```

如果显示 `detector: MultiNet`，说明 WakeNet 被离线模型抢占，检查 `afe_audio_engine.cc` 中 `CONFIG_USE_CUSTOM_WAKE_WORD` 条件。

**Q3：MQTT 连不上？**

- 确认 `ROBOT_LINK_USE_MQTT=y`
- 确认 WiFi 已连接
- 确认 Broker、端口、用户名、密码正确
- 确认 `CLIENT_ID` 没有和其他设备冲突
- 先看串口日志 `MqttRobotLink: connect failed` / `broker connected`

**Q4：改完 `config.json` 命令词没生效？**

`config.json` 不会自动写入 `sdkconfig`，必须重新跑 `scripts/build.py`，并重烧 `generated_assets.bin`。

**Q5：切换 ESP-IDF 版本后编译报 bootloader CMake cache 错误？**

```sh
idf.py fullclean
```

然后重新构建。

**Q6：`idf.py` 报 python / python3 路径不一致？**

统一用：

```sh
python3 "$IDF_PATH/tools/idf.py" build
python3 "$IDF_PATH/tools/idf.py" -p /dev/ttyACM0 flash monitor
```

**Q7：编译一直卡在 `prepare_components` / 下载组件？**

`managed_components/` 和 `dependencies.lock` 被 git 忽略，缺失时 IDF 会联网访问 `components.espressif.com`；网络不通就会长时间停在 `SYN-SENT`。

本机已有同依赖的 v6.0.1 组件缓存，可直接复制：

```sh
cd /home/vi3/AICode/robot-xiaozhi-esp32
cp -a ../robot-xiaozhi-esp32-sensor/managed_components .
cp -a ../robot-xiaozhi-esp32-sensor/dependencies.lock .
idf.py fullclean
idf.py set-target esp32s3
idf.py build
```

复制后再构建就不会再访问组件仓库；如果换回 v5.5.4，需要重新用 v5.5.4 解析组件，不能混用 v6.0.1 的锁文件。

---

## 10. 相关文档

- [离线命令词功能文档](../../../docs/05-离线命令词功能文档.md)
- [小车离线控制命令（UART）](../../../docs/ESP32S3语音控制小车_改造相关文档/ESP32S3_离线控制命令.md)
- [小车 MQTT 通信协议](../../../docs/ESP32S3语音控制小车_改造相关文档/ESP32S3_MQTT通信协议.md)
- [MCP 工具描述编写经验](../../../docs/ESP32S3语音控制小车_改造相关文档/ESP32S3_MCP工具描述编写经验.md)
- [ESP-IDF 开发环境使用指南](../../../docs/ESP-IDF开发环境使用指南.md)

---

## 11. 代码位置

```text
main/boards/my-custom-board/
├── compact_wifi_board.cc   # 板卡初始化、显示、按键
├── config.h                # 引脚和显示配置
├── config.json             # 构建变体
└── README.md

main/task/
├── robot_link.h            # UART/MQTT 抽象接口
├── robot_link_uart.h       # UART 实现
├── robot_link_mqtt.h/.cc   # MQTT 实现
├── robot_controller.h      # MCP 工具 + 离线命令
├── uart2.h/.cc             # UART2 驱动与 NDJSON 解析
└── uart_controller.h       # 兼容头
```

---

## 12. 安全提醒

- `stop` 是最高优先级，但必须保留物理停止按钮/断电手段
- MQTT 第一版使用 1883 明文，仅用于测试环境，不要暴露到公网
- MQTT 断线不会自动回退 UART；选择 MQTT 后串口链路不参与控制
- 实车测试先架空车轮，先测 `stop`，再测运动
