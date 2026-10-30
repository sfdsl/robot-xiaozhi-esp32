# ESP32S3 · 小车 MQTT 通信协议

更新：2026-10-30
适用：ESP32S3（Arduino/ESP-IDF）→ 云端 EMQX → 小车 `mqtt_bridge.py` → `robot_ui.app`

> 本文是 **ESP32S3 接入协议**。测试步骤见《MQTT功能测试说明.md》。
> 协议以小车当前实现为准：`01_Project/03_SLAM/mqtt_bridge.py`。

---

## 1. 连接参数

| 项 | 值 |
|---|---|
| Broker | `42.192.211.136` |
| MQTT 端口 | `1883`（当前测试环境，明文） |
| WebSocket 端口 | `8083`，Path `/mqtt`（仅面板调试用） |
| 用户名 | `robot_car`(这个是小车中的mqtt用户名) |
| 密码 | 小车 `~/.mqtt_pass` 的内容；**不要写进 git/文档/示例代码** |
| 设备 ID | `car01`（小车侧固定；话题前缀 `robot/`） |
| Client ID | ESP32 自己生成，必须**全局唯一**，例如 `esp32s3-car01-01` |
| 话题前缀 | `robot/car01/` |

ESP32S3 板子使用的 MQTT 用户名为 `robot_esp32s3`，密码为 `<MQTT_PASSWORD>`（本地保存，不要提交）。

### 安全说明

- 当前 `1883` 是**明文端口**，仅用于局域网/实验联调。
- 生产环境应使用 `8883` + TLS CA；ESP32 用 `WiFiClientSecure::setCACert()`，不要用 `setInsecure()`。
- 当前云端 TLS 监听尚未修好，所以现阶段只能临时用 `1883`；不要把这套配置直接暴露到公网。
- MQTT 账号密码与网页登录 `admin/<PASSWORD>` 是两套凭证，互不替代。

---

## 2. 话题

| 方向 | Topic | QoS | 用途 |
|---|---|---|---|
| ESP32 → 小车 | `robot/car01/task` | 1（或 0 + 应用层重试） | 下发控制任务 |
| 小车 → ESP32 | `robot/car01/result` | 1 | 每条任务回执 |
| 小车 → ESP32 | `robot/car01/telemetry` | 1 | 1 Hz 遥测 |
| 小车 → ESP32 | `robot/car01/presence` | 1，retain | `online` / `offline` |

建议 ESP32 连接成功后：

```text
subscribe robot/car01/result    QoS 1
subscribe robot/car01/telemetry QoS 1
subscribe robot/car01/presence  QoS 1
```

`presence` 是 retained 消息，连上就能看到当前在线状态；遗嘱消息会在桥异常掉线时由 Broker 发 `offline`。

---

## 3. 下行命令总则

发布到 `robot/car01/task`，payload 必须是 **UTF-8 JSON 对象**。

### 3.1 公共字段

| 字段 | 必填 | 类型 | 说明 |
|---|---|---|---|
| `dev` | 是 | string | 发送方标识，必须稳定且唯一，例如 `esp32s3-01` |
| `ts` | 建议 | number | epoch 秒；ESP32 用 SNTP 对时，不要用 `millis()` |
| `seq` | 是 | integer | 同一 `dev` 内严格递增；重启后不能归零 |
| `req_id` | 是 | string | 唯一请求 ID，≤80 字符 |
| `action` | 是 | string | `stop` / `goal` / `intent` / `manual` / `heartbeat` |
| `args` | 否 | object | 按 action 填写 |
| `on_disconnect` | 否 | string | `continue`（默认）或 `stop`；只对 `goal` 有意义 |

> `intent` 简写也支持：没有 `action` 时，`{"intent":"forward","args":{"duration":1.5}}`
> 会被自动转换。正式协议建议仍写 `action`，兼容性最好。

### 3.2 `seq` 和 `req_id` 规则

- `seq` **同一 `dev` 严格递增**。桥会丢弃 `seq` 回退/重复的消息。
- ESP32 重启后如果 `seq` 从 1 开始，桥可能把新消息当旧消息丢弃。
  - 推荐：把 `seq` 存 NVS，重启后继续递增。
  - 或者每次启动使用新的 `dev`（如 `esp32s3-01-a1b2`），但这样会失去同一设备的历史连续性。
- `req_id` 每条命令唯一；超时重试时保持**同一个 `req_id`**、递增 `seq`。
  - 桥有 300 秒幂等窗口：同 `req_id` 同参数只执行一次，回执带 `duplicate:true`。
  - 同 `req_id` 不同参数会被拒绝。

---

## 4. 下行命令

### 4.1 停止（最高优先级）

```json
{
  "dev": "esp32s3-01",
  "ts": 1793356000.0,
  "seq": 10,
  "req_id": "stop-001",
  "action": "stop",
  "args": {}
}
```

效果：取消巡逻/探索/导航/手动动作，立即停车。ESP32 上建议保留一个**物理停止按钮**，直接发这条命令；不要只依赖网络。

### 4.2 结构化意图（单步动作）

```json
{
  "dev": "esp32s3-01",
  "ts": 1793356001.0,
  "seq": 11,
  "req_id": "intent-001",
  "action": "intent",
  "args": {
    "intent": "forward",
    "args": {"duration": 1.5}
  }
}
```

支持的 `args.intent`：

| intent | 额外 args | 行为 |
|---|---|---|
| `stop` | — | 停止 |
| `forward` / `back` | `duration`（秒，可选） | 低速前进/后退，到时自动归零 |
| `left` / `right` | `duration`（秒，可选） | 原地转向 |
| `home` | — | 回原点 |
| `goto_place` | `name` | 去地点表中的地点 |
| `patrol_start` / `patrol_stop` | — | 开始/停止巡逻 |

> 手动连续控制不要用 `intent forward` 反复发；用下面的 `manual` 租约，否则容易触发模式抢占/限时逻辑。

### 4.3 手动速度（带租约）

```json
{
  "dev": "esp32s3-01",
  "ts": 1793356002.0,
  "seq": 12,
  "req_id": "manual-001",
  "action": "manual",
  "args": {
    "vx": 0.10,
    "wz": 0.0,
    "lease_ms": 600
  }
}
```

规则：

- `vx` 被钳位到 ±0.20 m/s，`wz` 到 ±1.0 rad/s。
- `lease_ms` 默认 600，范围 100~5000。
- 桥在租约期内按 ≤10 Hz 续发手动命令；**到期没有新消息会补发零速**，约 600 ms 内停车。
- ESP32 应每 **200~500 ms** 发一条 `manual` 或 `heartbeat` 续租。
- 连续控制建议 5~10 Hz，不要超过 10 Hz。
- 本地遥控/语音一旦接管，桥会静默退让，不抢控制权。

续租（不改变速度）：

```json
{
  "dev": "esp32s3-01",
  "ts": 1793356002.2,
  "seq": 13,
  "req_id": "hb-001",
  "action": "heartbeat",
  "args": {}
}
```

> 只有当前存在 manual 租约时，heartbeat 才有续租效果。

### 4.4 目标点（地点名）

```json
{
  "dev": "esp32s3-01",
  "ts": 1793356003.0,
  "seq": 14,
  "req_id": "goal-001",
  "action": "goal",
  "args": {"name": "充电位"},
  "on_disconnect": "stop"
}
```

### 4.5 目标点（坐标）

```json
{
  "dev": "esp32s3-01",
  "ts": 1793356004.0,
  "seq": 15,
  "req_id": "goal-002",
  "action": "goal",
  "args": {
    "x": 6.61,
    "y": -1.02,
    "map_id": "可选，换图后用于校验"
  },
  "on_disconnect": "stop"
}
```

`name` 和 `x/y` 二选一；地点名不存在会被拒绝。`on_disconnect=stop` 表示桥断链时终止该远程目标。

---

## 5. 上行回执 `robot/car01/result`

每条任务都会回一条：

```json
{
  "req_id": "intent-001",
  "ok": true,
  "msg": "已执行",
  "dev": "car01",
  "ts": 1793356001.4,
  "seq": 27
}
```

| 字段 | 说明 |
|---|---|
| `req_id` | 对应下行请求 |
| `ok` | 是否成功 |
| `msg` | 人可读结果/拒绝原因 |
| `dev` | 固定 `car01` |
| `ts` | 小车侧时间 |
| `seq` | 小车上行序号 |
| `duplicate` | 幂等命中时可能出现，表示未重复执行 |

ESP32 处理建议：

- 用 `req_id` 匹配请求，不要用 `seq` 匹配。
- `ok=false` 时把 `msg` 显示到屏幕/串口；不要静默重试会动车的命令。
- 超时（例如 3 秒）可重发同一 `req_id`，但 `seq` 必须递增。

---

## 6. 遥测与在线状态

### `robot/car01/telemetry`（1 Hz）

```json
{
  "dev": "car01",
  "ts": 1793356005.0,
  "seq": 28,
  "pose": {"x": 1.23, "y": -0.45, "yaw": 0.78},
  "vel": {"vx": 0.1, "wz": 0.0},
  "battery": {"voltage": 12.1, "pct": 76.0},
  "mode": {"mode": "TELEOP", "holder": "mqtt"},
  "goal": null,
  "map_id": "…"
}
```

无定位/无底盘时，`pose`、`vel`、`battery` 可能为 `null`，这是正常的。

### `robot/car01/presence`

payload 是纯文本字符串，不是 JSON：

```text
online
offline
```

桥连接成功后发布 `online`（retain + 遗嘱），异常掉线时由 Broker 代发 `offline`。
建议 ESP32 用它判断小车是否在线，但**不要因为收到 online 就自动发运动命令**。

---

## 7. ESP32S3 实现要点

### 7.1 库与缓冲区

- 推荐：`PubSubClient` + `ArduinoJson`（或 `AsyncMqttClient`，需要 QoS 1 发布时）。
- `PubSubClient` 默认 buffer 256 字节，遥测 JSON 可能超过；连接前设置：

```cpp
client.setBufferSize(2048);
```

- 回调里只做解析/置标志，不要长时间阻塞；主循环负责重连和发命令。
- ESP32S3 的 `loop()` 不要 `delay()` 太久，否则 manual 心跳会断。

### 7.2 连接骨架

```cpp
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "secrets.h"      // WIFI_SSID / WIFI_PASS / MQTT_PASS，不提交 git

WiFiClient net;
PubSubClient mqtt(net);

const char* TOPIC_TASK   = "robot/car01/task";
const char* TOPIC_RESULT = "robot/car01/result";
const char* TOPIC_TELEM  = "robot/car01/telemetry";
const char* TOPIC_PRES   = "robot/car01/presence";

void onMqtt(char* topic, byte* payload, unsigned int len) {
  // 只处理 result/telemetry/presence，避免阻塞
}

void connectMqtt() {
  mqtt.setServer("42.192.211.136", 1883);
  mqtt.setBufferSize(2048);
  mqtt.setCallback(onMqtt);
  if (!mqtt.connected()) {
    mqtt.connect("esp32s3-car01-01", "robot_car", MQTT_PASS);
    mqtt.subscribe(TOPIC_RESULT, 1);
    mqtt.subscribe(TOPIC_TELEM, 1);
    mqtt.subscribe(TOPIC_PRES, 1);
  }
}
```

> 端口 1883 只适用于当前测试环境；生产改为 `8883` 并配置 `WiFiClientSecure` + CA。

### 7.3 发布命令

```cpp
uint32_t seq = 0;   // 实际应存 NVS，重启继续递增

void sendStop() {
  char buf[256];
  snprintf(buf, sizeof(buf),
    "{\"dev\":\"esp32s3-01\",\"ts\":%lu,\"seq\":%lu,"
    "\"req_id\":\"stop-%lu\",\"action\":\"stop\",\"args\":{}}",
    (unsigned long)time(nullptr), (unsigned long)++seq,
    (unsigned long)millis());
  mqtt.publish(TOPIC_TASK, buf);
}
```

### 7.4 手动控制与心跳

```text
每 200~500 ms：
  发 manual 或 heartbeat（seq 递增）
停止操作：
  立即发 action=stop
网络断开：
  停止发 manual；桥会在租约到期后自动补零
```

不要用 `delay(1000)` 做 manual 控制；用 `millis()` 定时，避免租约过期。

### 7.5 时间与 seq

- `ts` 用 SNTP 对时后的 `time(nullptr)`；没有网络时间时可传 `0`，但推荐对时。
- `seq` 存 NVS，重启继续递增；否则桥的乱序防护可能把重启后的低 seq 丢掉。
- `req_id` 可用 `dev + 递增号`，保证不重复。

---

## 8. 联调验收清单

按顺序做，车轮先架空：

| # | 操作 | 期望 |
|---|---|---|
| 1 | ESP32 连接 Broker，订阅结果/遥测 | `presence online`，telemetry 约 1 Hz |
| 2 | 发 `action=stop` | result `ok:true`，车不动 |
| 3 | 发 `action=intent, args.intent=forward, duration=1` | result `ok:true`，前进约 1 秒后停 |
| 4 | 发 `manual vx=0.1`，持续 500 ms 心跳 | 车缓行；停止心跳后约 600 ms 内停 |
| 5 | 发 `goal name=充电位` | 有定位时出发；无定位时 `ok:false` 说明原因 |
| 6 | 用同一 `req_id` 重发、seq+1 | result `duplicate:true`，不重复执行 |
| 7 | 发回退的 `seq` | 桥丢弃，不产生新动作 |
| 8 | 断开 ESP32 WiFi | 桥在租约到期后补零停车 |
| 9 | 发非法 JSON / `action=fly` | result `ok:false`，桥不崩、车不动 |

---

## 9. 安全约束（必须遵守）

1. `action=stop` 是最高优先级；ESP32 必须保留物理停止按钮/断电手段。
2. 任何 MQTT 命令都不绕过 `control_mux → collision_monitor` 安全链。
3. `manual` 必须有心跳租约；不要发一次 `vx=0.1` 就认为车会一直走。
4. 不要用 `--no-tls`/1883 把控制面暴露到公网；生产必须 TLS。
5. 密码只放在 ESP32 NVS/`secrets.h`，不要提交到 git；文档和串口日志不要打印密码。
6. 实车测试先架空车轮，先测 `stop`，再测运动命令。
