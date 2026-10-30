# ESP32S3 · MCP 工具描述编写经验

更新：2026-10-30
适用：在 xiaozhi-esp32 中通过 `McpServer::AddTool()` 增加自定义工具，尤其是云端自然语言控制小车的场景。

---

## 1. 一句话结论

`AddTool()` 的第二个参数不是注释，而是**发给大模型的工具说明（prompt）**。它直接决定模型会不会调用这个工具、参数填得对不对、返回结果读得懂不懂。

长度没有统一标准，判断依据只有一条：

> 模型需要多少信息，才能稳定地"选对工具、填对参数、读懂返回"。

---

## 2. description 到底去了哪里

调用链：

```text
McpServer::AddTool(name, description, properties, callback)
        │
        ▼
McpTool(name, description, properties, callback)
        │
        ▼
McpTool::to_json()  →  "description" 字段
        │
        ▼
MCP tools/list  →  云端 / 大模型 system prompt
```

关键代码：

```232:237:main/mcp_server.h
    std::string to_json() const {
        ...
        cJSON_AddStringToObject(json, "name", name_.c_str());
        cJSON_AddStringToObject(json, "description", description_.c_str());
```

因此：

- 改 description 等于改模型的行为，不是在改代码可读性
- 每次会话/tools 列表下发时都会带上，**直接影响 token 消耗和首字延迟**
- 描述里的错别字、歧义、过期信息，都会变成模型的误调用

---

## 3. 两个真实例子

### 3.1 `stm32.get_environment`：长描述

代码位置：`main/boards/common/onenet_device.h`

```cpp
mcp_server.AddTool("stm32.get_environment",
    "Get the latest environment data from the STM32 home monitor: "
    "temperature_celsius, humidity_percent, flame (0/1), shock (0/1) and state "
    "(0 normal, 1 warning, 2 danger). Use this tool when the user asks about "
    "the temperature, humidity or home safety.",
    PropertyList(),
    ...);
```

这段长描述承担了四件事：

| 内容 | 作用 |
|---|---|
| `Get the latest environment data...` | 说明工具用途 |
| `temperature_celsius, humidity_percent, flame, shock, state` | 告诉模型返回哪些字段 |
| `flame (0/1)`、`state (0 normal, 1 warning, 2 danger)` | 解释字段编码，避免模型把 `state=2` 说成"两个设备" |
| `Use this tool when the user asks about...` | 建立自然语言到工具的映射，避免漏调 |

它必须长，原因是：

1. 这个工具**没有参数**，`PropertyList()` 是空的，没有参数 schema 可以承载信息
2. 返回值是 JSON 字符串，字段名和取值含义模型无法自行推断
3. 用户不会说"调用环境查询工具"，只会说"家里热不热""安全吗"，需要给出触发条件

同理，`stm32.control_device` 的描述也很长，因为 `Property` 类**没有 description 字段**，`identifier` 支持哪些值只能写在工具描述里：

```cpp
"identifier is one of: relay (cooling fan, value 0/1), buzzer (0/1), "
"led (0/1), rgb (0 red, 1 green, 2 blue, 3 off), get_status, ai_analyze, ..."
```

### 3.2 `self.question.Introduce_yourself`：短描述

代码位置：`main/task/uart_controller.h`

```cpp
mcp_server.AddTool("self.question.Introduce_yourself",
    "介绍一下你自己",
    PropertyList(),
    [this](const PropertyList &properties) -> ReturnValue {
        set_program_num(1);
        publish_message(get_sensor_data());
        return 1;
    });
```

它可以短，原因是：

- 无参数、无业务参数
- 返回一个 `int` 程序号，作用是触发本地 UI 切页/发布消息
- description 实际被当成**用户问句匹配词**使用，`self.question.*` 前缀已经表明分类

但这是取巧写法，有两个隐患：

1. 描述同时充当"功能说明"和"触发词"，语义耦合，后续改文案可能改变触发行为
2. 返回 `1` 对模型没有可读意义，模型只能回答"已为你打开"，无法告知真实结果

---

## 4. 长短的真实权衡

| 写法 | 收益 | 代价 |
|---|---|---|
| 描述过短 | 省 token、响应快 | 模型漏调、选错工具、参数幻觉 |
| 描述过长 | 调用准确、参数正确 | token 增加、首字延迟、prompt cache 失效 |

补充两点：

- `main/mcp_server.cc` 的开头注释说明，工具顺序是为了利用 **prompt cache**，常用工具放在前面。描述频繁改动会导致缓存前缀变化，间接增加延迟。
- `main/task/uart_controller.h` 中注释提到 **MCP tool 最多只支持 20 个**。工具数量本身有限，更要把每个工具的说明写清楚，而不是靠堆工具。

原则：**说明必要信息，不写实现细节**。

---

## 5. 推荐模板

有参数的工具：

```text
<动词开头，一句话说明用途>。

Args:
  `intent`: one of `stop`, `forward`, `back`, `left`, `right`, ...
  `duration`: seconds, optional, max 3.
  `angle`: degrees, optional, max 180.

Return:
  A JSON object with `ok` (bool) and `msg` (string).

Use this tool when the user asks to <典型说法 1/2/3>.
Do not use it for <容易混淆的场景>.
```

无参数的工具：

```text
<一句话用途>: <返回字段 1>, <字段 2>, <字段 3> (<取值语义>).
Use this tool when the user asks about <自然语言场景>.
```

写法要求：

- 优先英文、动词开头；中文只作为用户说法示例
- 参数取值是有限枚举时，**全部列出**
- 返回字段的编码含义必须写清楚（0/1、单位、范围）
- 明确"何时使用"，必要时写"不要用于"
- 不写内部变量名、日志格式、函数名、实现步骤
- 涉及运动的工具必须写安全约束（限速、停止优先、超时归零）

---

## 6. 小车控制工具的写法建议

云端控制和离线命令词应使用**同一套 intent 词表**，避免两套语义：

```text
stop, forward, back, left, right, home,
goto_place, patrol_start, patrol_stop
```

示例（新增车控 MCP 工具时）：

```cpp
mcp_server.AddTool("car.control",
    "Control the robot car over UART. Use this tool for movement requests.\n"
    "Args:\n"
    "  `intent`: one of stop, forward, back, left, right, home, "
    "goto_place, patrol_start, patrol_stop.\n"
    "  `duration`: seconds, optional, max 3, for forward/back/left/right.\n"
    "  `angle`: degrees, optional, for left/right.\n"
    "  `name`: place name, required only for goto_place.\n"
    "Return:\n"
    "  JSON with `ok` (bool) and `msg` (string).\n"
    "Safety:\n"
    "  `stop` has the highest priority and must be sent immediately.\n"
    "  Never invent coordinates or place names.",
    PropertyList({
        Property("intent", kPropertyTypeString),
        Property("duration", kPropertyTypeInteger, 1, 1, 3)
    }),
    [](const PropertyList& properties) -> ReturnValue {
        // 在这里把 intent 转成 UART NDJSON 发给 RK3588
        return "{\"ok\":true,\"msg\":\"accepted\"}";
    });
```

要点：

- 把《ESP32S3_离线控制命令.md》第 1.3 节的 intent 表原样搬进 description，模型和离线识别器保持一致
- `stop` 单独强调最高优先级，不要和其他动作混在一句话里
- `goto_place` 明确只能查地点表，禁止模型编造坐标
- 运动类参数给出上限（`duration ≤ 3`、限速 0.10 m/s），让模型主动收敛

---

## 7. 上线前检查清单

- [ ] 工具名是动词/资源组合，能看出用途（`stm32.control_device`、`car.control`）
- [ ] description 第一句就说清"做什么"
- [ ] 所有参数都写了取值范围或枚举
- [ ] 返回字段和取值语义写全
- [ ] 写了"何时使用"，必要时写了"不要用于"
- [ ] 没有实现细节、日志、内部变量名
- [ ] 运动/执行类工具写了安全约束
- [ ] 描述稳定，不随版本频繁改动（保护 prompt cache）
- [ ] 工具总数控制在限制内（代码注释：最多 20 个）

---

## 8. 常见反例

| 反例 | 问题 |
|---|---|
| `"Get data"` | 模型不知道查什么、何时查 |
| `"控制设备"` | 没有参数枚举，模型只能猜 `identifier` |
| 把用户问句当所有工具的描述 | 只适合固定问答路由，不适合真实硬件控制 |
| 描述里写 `ESP_LOGW(...)`、函数名 | 浪费 token，模型不关心 |
| 返回 `state=2` 却不解释 | 模型会复述错误含义 |

---

## 9. 相关代码

| 文件 | 内容 |
|---|---|
| `main/mcp_server.h` | `McpTool::to_json()` 把 description 写入 MCP schema |
| `main/mcp_server.cc` | `AddTool()`、内置工具、工具顺序与 prompt cache 注释 |
| `main/boards/common/onenet_device.h` | 长描述范例：环境查询、设备控制 |
| `main/task/uart_controller.h` | 短描述范例：固定问答/页面跳转 |
| `ESP32S3_离线控制命令.md` | 小车 intent 词表与安全约束 |
