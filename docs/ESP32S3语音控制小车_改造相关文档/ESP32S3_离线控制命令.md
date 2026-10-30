# ESP32S3 · 小车离线控制命令交接文档

更新：2026-10-30
适用：ESP32S3 通过 **UART 串口**或**机器人本机 HTTP（局域网）**控制小车。

> 本文只讲“不依赖云端”的控制链路。
> 云端 MQTT（`robot/car01/task`）见《ESP32S3_MQTT通信协议.md》。
> 测试步骤见《MQTT功能测试说明.md》。

---

## 0. 先选链路

| 场景 | 推荐链路 | 依赖 | 能做什么 |
|---|---|---|---|
| 小车无 WiFi / 无云端 / 要求最稳 | **UART 串口 NDJSON** | 只需 UART 线 | 停止、前后左右、回原点、去地点、巡逻 |
| ESP32S3 和小车在同一 WiFi | **本机 HTTP** | 局域网 + token | 停止、意图、连续手动、坐标目标 |
| 需要跨公网/云端 | MQTT | 云端 Broker | 完整任务/遥测，见 MQTT 协议 |

**离线优先选串口**：不依赖 WiFi、不依赖云端、不需要网页登录 token。

---

## 1. UART 串口链路（推荐离线方案）

### 1.1 物理层

| 项 | 值 |
|---|---|
| 电平 | 3.3V TTL |
| 波特率 | `115200` |
| 数据格式 | 8N1，无流控 |
| 接线 | ESP32S3 TX → RK3588 RX，ESP32S3 RX → RK3588 TX，**共地** |
| 线长 | 板间直连 < 1 m |
| RK3588 设备 | `--serial /dev/ttyUSB0` 或 SoC UART `/dev/ttyS3` / `/dev/ttyS7` |
| 禁用 | **`/dev/ttyACM0`**（底盘 base_driver 占用） |

> 不要把 ESP32S3 的调试日志和小车协议混在同一条 UART 上；调试用另一路 USB CDC。

### 1.2 帧格式

UTF-8 NDJSON：**一行一条 JSON，以 `\n` 结尾**，单条 ≤ **512 字节**。

```text
{"intent":"forward","args":{"duration":1.5},"req_id":"esp32-0001"}\n
```

- 非 JSON / 超长 / 缺少 `intent`：返回 `ok:false`，不执行、不崩溃。
- `intent` 必填，且必须在有限词表内。
- `stop` 可以不带 `req_id`；其他命令必须带。
- `req_id` ≤80 字符；300 秒内同一 `req_id` 不重复执行。
- 同一 `req_id` 不同参数会被拒绝。
- `ts` 可选（epoch 秒）；串口路径**不做严格时间校验**，主要用于日志/上层统一。

### 1.3 命令词表

| `intent` | 参数 | 行为 |
|---|---|---|
| `stop` | 无 | 最高优先级：停巡逻/导航/手动动作，直通本地停止链 |
| `forward` | `duration` 秒，可选，≤3 | 前进，限速 ≤0.10 m/s，到时自动归零 |
| `back` | `duration` 秒，可选，≤3 | 后退，同上 |
| `left` | `duration` 或 `angle` 度 | 左转，角速度 ≤0.50 rad/s |
| `right` | `duration` 或 `angle` 度 | 右转，同上 |
| `home` | 无 | 回建图起点/原点（需定位可用） |
| `goto_place` | `name` 必填 | 去地点表 `robot_map.places.json` 中的地点 |
| `patrol_start` | 无 | 开始巡逻 |
| `patrol_stop` | 无 | 停止巡逻 |

> 串口**不支持** `manual` / 坐标 `goal` / 任意 `x,y`；需要连续手动或坐标目标请走本机 HTTP。
> `goto_place` 只查地点表，不允许凭空造坐标。

### 1.4 命令示例

停止（最高优先）：

```json
{"intent":"stop"}
```

前进 1.5 秒：

```json
{"intent":"forward","args":{"duration":1.5},"req_id":"esp32-0001"}
```

左转 90 度：

```json
{"intent":"left","args":{"angle":90},"req_id":"esp32-0002"}
```

去充电位：

```json
{"intent":"goto_place","args":{"name":"充电位"},"req_id":"esp32-0003"}
```

开始/停止巡逻：

```json
{"intent":"patrol_start","req_id":"esp32-0004"}
{"intent":"patrol_stop","req_id":"esp32-0005"}
```

### 1.5 应答格式

每条命令回一行 JSON：

```json
{"ack":"esp32-0001","ok":true,"msg":"前进 1.5s（限速 0.10 m/s）"}
```

拒绝示例：

```json
{"ack":"esp32-0003","ok":false,"msg":"地点不存在：会议室"}
```

`stop` 的应答：

```json
{"ack":"stop","ok":true,"msg":"已停止（巡逻/导航/手动动作全部清除）"}
```

ESP32S3 处理建议：

- 用 `ack` 匹配 `req_id`。
- `ok=false` 时显示/播报 `msg`，不要自动重试会动车的命令。
- `stop` 不依赖 `req_id`，建议物理按钮直接发。

### 1.6 启动串口链路

机器人进程内启动（推荐）：

```bash
# 不启动 MQTT，只起定位+导航+串口
~/RobotCode/start_robot.sh --mode localization --nav2 --ekf --serial /dev/ttyUSB0
```

或者用别名时额外指定串口：

```bash
robotnav --ekf --serial /dev/ttyUSB0
```

> `robotnav` 别名默认还带 MQTT；没有云端时 MQTT 可能报连接失败，但串口链路不受影响。
> 如果只想离线，建议直接用上面的 `start_robot.sh ... --serial`。

独立串口进程（app 已经在跑时）：

```bash
cd ~/RobotCode/01_Project/03_SLAM
python3 robot_ui/serial_cmd.py --serial /dev/ttyUSB0 \
  --ui http://127.0.0.1:8080
```

无硬件自测：

```bash
python3 robot_ui/serial_cmd.py --demo
python3 robot_ui/serial_cmd.py --file /tmp/lines.txt
```

看串口状态：

```bash
curl -s http://127.0.0.1:8080/voice/status | python3 -m json.tool | grep -A6 serial
```

### 1.7 断链和安全

- 串口断开：`serial_cmd` 自动退避重连，不影响已批准任务。
- 手动动作：限时归零 + `CMD_TIMEOUT=0.6s` 看门狗；串口断了不会持续动。
- `stop` 是本地停止链，不依赖 WiFi/云端。
- 建议 ESP32S3 保留物理停止按钮/断电手段。

---

## 2. 本机 HTTP 链路（局域网，无云端）

适合 ESP32S3 有 WiFi、能访问小车 8080，但不想经过云端 MQTT 的场景。

### 2.1 基础

```text
Base: http://<小车IP>:8080
认证：登录后的 Cookie，或 ?k=<token>
token：小车 ~/.robot_ui_token（0600）
```

> token 在 `robot_ui` 重启后会变化。ESP32S3 如果拿不到 token，优先用串口离线链路。
> 本机 HTTP 不需要云端，但仍依赖 WiFi/局域网。

### 2.2 可用入口

| 入口 | 方法 | 用途 |
|---|---|---|
| `/stop` | GET | 最高优先停车/清除任务 |
| `/cmd` | GET | 连续手动速度（无 request_id） |
| `/task/request` | GET | `stop` / `manual` / 坐标 `goal` |
| `/voice/intent` | GET | 结构化意图（与串口同一词表） |
| `/state` | GET | 只读状态 |
| `/voice/status` | GET | 串口/MQTT/意图状态 |

### 2.3 停止

```bash
curl 'http://<小车IP>:8080/stop?k=<token>'
```

返回纯文本 `stopped`。这是最简单可靠的本地停车入口。

### 2.4 连续手动（推荐 `/cmd`）

```bash
# 按 5~10 Hz 重发；松手/停止时发零速
curl 'http://<小车IP>:8080/cmd?vx=0.10&wz=0.0&k=<token>'
curl 'http://<小车IP>:8080/cmd?vx=0.0&wz=0.0&k=<token>'
```

要点：

- `/cmd` 没有 `request_id`，适合摇杆式连续控制。
- 必须按 **5~10 Hz** 重发；不发后约 `0.6s` 看门狗归零。
- `vx` 会被限幅，实际建议 ≤0.10 m/s。

也可以走 `/task/request`，但 `request_id` 每条都要不同（否则幂等会把它当重复请求忽略）：

```bash
curl 'http://<小车IP>:8080/task/request?source=test&action=manual&request_id=esp32-m1&vx=0.10&wz=0.0&k=<token>'
curl 'http://<小车IP>:8080/task/request?source=test&action=manual&request_id=esp32-m2&vx=0.10&wz=0.0&k=<token>'
```

- `/task/request` 的 `source` 允许 `web/mqtt/voice/test`，ESP32 建议 `test`。
- `/task/request` 的手动控制**没有租约**，仍然依赖 0.6s 看门狗。

### 2.5 坐标目标

```bash
curl 'http://<小车IP>:8080/task/request?source=test&action=goal&request_id=esp32-g1&x=6.61&y=-1.02&k=<token>'
```

可选 `map_id` 校验：

```text
&map_id=<当前地图ID>
```

### 2.6 结构化意图（与串口同词表）

```bash
curl --get 'http://<小车IP>:8080/voice/intent' \
  --data-urlencode 'source=serial' \
  --data-urlencode 'intent=forward' \
  --data-urlencode 'args={"duration":1.5}' \
  --data-urlencode 'req_id=esp32-h1' \
  --data-urlencode 'k=<token>'
```

这等价于串口发：

```json
{"intent":"forward","args":{"duration":1.5},"req_id":"esp32-h1"}
```

### 2.7 HTTP 的局限

- 需要 token；token 会随 app 重启变化。
- `/task/request` 的手动控制**没有远程租约**，必须自己持续发；断了靠 0.6s 看门狗。
- 没有 MQTT 的 `seq`/回执主题；回执是 HTTP JSON。
- 如果 WiFi 不稳定，优先串口。

---

## 3. 能力对照

| 能力 | 串口 | 本机 HTTP |
|---|---|---|
| 停止 | ✓ | ✓ |
| 前后左右 | ✓（限时） | ✓（限时或持续手动） |
| 回原点 | ✓ | ✓ |
| 去地点 | ✓ | ✓ |
| 坐标目标 | ✗ | ✓ |
| 连续手动 | ✗ | ✓（需持续发） |
| 巡逻 | ✓ | ✓ |
| 需要 WiFi | ✗ | ✓ |
| 需要 token | ✗ | ✓ |
| 依赖云端 | ✗ | ✗ |

---

## 4. ESP32S3 串口伪代码

```cpp
// 115200 8N1; 一行一条 JSON，\n 结尾
void sendCmd(const char* json) {
  Serial2.print(json);
  Serial2.print('\n');
}

void sendStop() {
  sendCmd("{\"intent\":\"stop\"}");
}

void sendForward() {
  sendCmd("{\"intent\":\"forward\",\"args\":{\"duration\":1.5},"
          "\"req_id\":\"esp32-0001\"}");
}
```

接收 ACK 时按行解析 JSON，匹配 `ack == req_id`。不要把调试日志写到同一条 UART。

---

## 5. 联调验收

| # | 测试 | 期望 |
|---|---|---|
| 1 | 串口发 `stop` | 回 `ok:true`，车不动 |
| 2 | 发 `forward duration=1` | 回 `ok:true`，前进约 1 秒后停 |
| 3 | 发 `left angle=90` | 回 `ok:true`，左转后停 |
| 4 | 发不存在的 `goto_place` | `ok:false`，车不动 |
| 5 | 重复 `req_id` | 不重复执行 |
| 6 | 发非法 JSON/超长帧 | `ok:false`，不崩溃 |
| 7 | 拔掉串口线 | 车在 0.6s 看门狗内停 |
| 8 | 本机 HTTP 发 `/stop` | 返回 `stopped` |
| 9 | 本机 HTTP 发 `manual` 后停发 | 0.6s 内停 |

---

## 6. 交接注意事项

1. **串口优先**：完全离线、无 token、无 WiFi，最适合 ESP32S3。
2. `stop` 必须保留物理按钮；不要只依赖 UART/HTTP。
3. 串口只支持意图，不支持连续速度/坐标；需要这些走本机 HTTP。
4. `goto_place` 需要地点表和定位；没有定位/换图会拒绝。
5. 任何命令都不绕过 `control_mux → collision_monitor` 安全链。
6. 先架空车轮，先测 `stop`，再测运动。
