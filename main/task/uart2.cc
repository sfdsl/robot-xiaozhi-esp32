#include <stdio.h>
#include <string.h>

#include <atomic>
#include <mutex>
#include <string>

#include "esp_log.h"
#include "esp_timer.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "cJSON.h"

#include "uart2.h"

#define TAG "uart_car"

// 串口接收缓冲区与任务参数
#define UART_RX_BUF_SIZE        1024
#define UART_TX_BUF_SIZE        1024
#define UART_EVENT_QUEUE_SIZE   20
#define UART_RX_CHUNK           128
#define UART_RX_TASK_STACK      4096
#define UART_RX_TASK_PRIO       5
// 工具回调运行在主任务，TX 等待时间不能过长
#define UART_TX_TIMEOUT_MS      20

// 运动参数安全上限（机器人侧还会再校验一次）
#define MOTION_MIN_SEC       0.1f
#define MOTION_MAX_SEC       3.0f
#define TURN_MIN_DEG         1
#define TURN_MAX_DEG         180

// 板载模拟开关（保留原有接线，选择 UART2 通道）
#define MUX_INH  GPIO_NUM_8
#define MUX_A    GPIO_NUM_13
#define MUX_B    GPIO_NUM_14

static bool s_inited = false;
static bool s_rx_task_started = false;
static QueueHandle_t s_uart_queue = nullptr;
static std::mutex s_tx_mutex;
static std::mutex s_pending_mutex;
static std::mutex s_exchange_mutex;
static SemaphoreHandle_t s_ack_sem = nullptr;
static std::atomic<uart2_ack_callback_t> s_ack_callback{nullptr};

static std::string s_pending_req_id;
static std::string s_pending_msg;
static bool s_pending_ok = false;
static bool s_has_pending = false;

static std::atomic<uint32_t> s_req_seq{0};

static void feed_rx_bytes(const uint8_t *data, size_t len,
                          std::string &line, bool &drop_line);

static void select_io_init(void)
{
    gpio_config_t io_conf = {};
    io_conf.intr_type = GPIO_INTR_DISABLE;
    io_conf.mode = GPIO_MODE_OUTPUT;
    io_conf.pin_bit_mask = (1ULL << MUX_INH) | (1ULL << MUX_A) | (1ULL << MUX_B);
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
    gpio_config(&io_conf);

    gpio_set_level(MUX_INH, 0);
    gpio_set_level(MUX_A, 1);   // 沿用原板卡通道选择
    gpio_set_level(MUX_B, 1);
}

static std::string make_req_id(void)
{
    uint32_t seq = s_req_seq.fetch_add(1, std::memory_order_relaxed) & 0xFFFF;
    uint32_t stamp = static_cast<uint32_t>(esp_timer_get_time() & 0xFFFFFFFF);
    char buf[32];
    snprintf(buf, sizeof(buf), "esp32-%08lx-%04lx",
             static_cast<unsigned long>(stamp), static_cast<unsigned long>(seq));
    return std::string(buf);
}

// 一行 NDJSON 写到 UART2，自动补 '\n'。
static bool write_line(const std::string &line)
{
    if (line.empty()) {
        return false;
    }
    // 单条帧 ≤512 字节（含换行）
    if (line.size() + 1 > UART2_CMD_MAX_LEN) {
        ESP_LOGE(TAG, "frame too long: %u bytes", static_cast<unsigned>(line.size()));
        return false;
    }

    std::lock_guard<std::mutex> lock(s_tx_mutex);
    int written = uart_write_bytes(UART2_CAR_UART_NUM, line.data(), line.size());
    if (written != static_cast<int>(line.size())) {
        ESP_LOGE(TAG, "uart tx failed: %d/%u", written, static_cast<unsigned>(line.size()));
        return false;
    }
    if (uart_write_bytes(UART2_CAR_UART_NUM, "\n", 1) != 1) {
        ESP_LOGE(TAG, "uart tx newline failed");
        return false;
    }
    uart_wait_tx_done(UART2_CAR_UART_NUM, pdMS_TO_TICKS(UART_TX_TIMEOUT_MS));
    ESP_LOGI(TAG, "TX %s", line.c_str());
    return true;
}

static bool send_intent(const char *intent, const char *args_json, const char *req_id)
{
    if (!s_inited) {
        ESP_LOGE(TAG, "uart2 not initialized");
        return false;
    }
    if (intent == nullptr || intent[0] == '\0' || strlen(intent) > 32) {
        ESP_LOGE(TAG, "invalid intent");
        return false;
    }

    cJSON *root = cJSON_CreateObject();
    if (root == nullptr) {
        return false;
    }
    cJSON_AddStringToObject(root, "intent", intent);

    if (args_json != nullptr && args_json[0] != '\0') {
        cJSON *args = cJSON_Parse(args_json);
        if (args == nullptr) {
            ESP_LOGE(TAG, "invalid args json: %s", args_json);
            cJSON_Delete(root);
            return false;
        }
        cJSON_AddItemToObject(root, "args", args);
    }

    if (req_id != nullptr && req_id[0] != '\0') {
        cJSON_AddStringToObject(root, "req_id", req_id);
    }

    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (text == nullptr) {
        return false;
    }

    bool ok = write_line(std::string(text));
    cJSON_free(text);
    return ok;
}

static void handle_ack(const char *ack, bool ok, const char *msg)
{
    bool matched = false;
    {
        std::lock_guard<std::mutex> lock(s_pending_mutex);
        if (s_has_pending && s_pending_req_id == ack) {
            s_pending_ok = ok;
            s_pending_msg = msg;
            s_has_pending = false;
            matched = true;
        }
    }
    if (matched && s_ack_sem != nullptr) {
        xSemaphoreGive(s_ack_sem);
    }

    // 回调在接收任务上下文中执行，禁止阻塞
    uart2_ack_callback_t callback = s_ack_callback.load();
    if (callback != nullptr) {
        callback(ack, ok, msg);
    }
}

static void handle_rx_line(const std::string &line)
{
    cJSON *root = cJSON_Parse(line.c_str());
    if (root == nullptr) {
        ESP_LOGW(TAG, "RX invalid json: %s", line.c_str());
        return;
    }

    cJSON *ack = cJSON_GetObjectItem(root, "ack");
    if (cJSON_IsString(ack)) {
        cJSON *ok = cJSON_GetObjectItem(root, "ok");
        cJSON *msg = cJSON_GetObjectItem(root, "msg");
        bool ok_value = cJSON_IsTrue(ok);
        const char *msg_value = cJSON_IsString(msg) ? msg->valuestring : "";
        ESP_LOGI(TAG, "RX ack=%s ok=%d msg=%s", ack->valuestring, ok_value, msg_value);
        handle_ack(ack->valuestring, ok_value, msg_value);
    } else {
        ESP_LOGW(TAG, "RX unknown frame: %s", line.c_str());
    }

    cJSON_Delete(root);
}

static void feed_rx_bytes(const uint8_t *data, size_t len,
                          std::string &line, bool &drop_line)
{
    for (size_t i = 0; i < len; ++i) {
        char c = static_cast<char>(data[i]);
        if (c == '\n') {
            if (!drop_line) {
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                if (!line.empty()) {
                    handle_rx_line(line);
                }
            }
            line.clear();
            drop_line = false;
        } else if (drop_line) {
            continue;
        } else if (line.size() < UART2_CMD_MAX_LEN) {
            line.push_back(c);
        } else {
            ESP_LOGW(TAG, "RX frame too long, dropped");
            line.clear();
            drop_line = true;
        }
    }
}

// UART2 接收任务：由 InitSensorsTasks() 创建，处理 UART 事件队列中的数据
void uart_event_task(void *pvParameters)
{
    (void)pvParameters;
    uart_event_t event;
    std::string line;
    line.reserve(256);
    bool drop_line = false;
    uint8_t chunk[UART_RX_CHUNK];

    while (true) {
        if (s_uart_queue == nullptr) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (xQueueReceive(s_uart_queue, &event, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        switch (event.type) {
        case UART_DATA: {
            size_t remaining = event.size;
            while (remaining > 0) {
                size_t want = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
                int len = uart_read_bytes(UART2_CAR_UART_NUM, chunk, want,
                                          pdMS_TO_TICKS(100));
                if (len <= 0) {
                    break;
                }
                feed_rx_bytes(chunk, static_cast<size_t>(len), line, drop_line);
                remaining -= static_cast<size_t>(len);
            }
            break;
        }
        case UART_FIFO_OVF:
        case UART_BUFFER_FULL:
            ESP_LOGW(TAG, "uart %s, flush rx buffer",
                     event.type == UART_FIFO_OVF ? "fifo overflow" : "buffer full");
            uart_flush_input(UART2_CAR_UART_NUM);
            xQueueReset(s_uart_queue);
            line.clear();
            drop_line = false;
            break;
        case UART_BREAK:
            ESP_LOGW(TAG, "uart rx break");
            break;
        case UART_PARITY_ERR:
            ESP_LOGW(TAG, "uart parity error");
            break;
        case UART_FRAME_ERR:
            ESP_LOGW(TAG, "uart frame error");
            break;
        default:
            break;
        }
    }
}

static void start_rx_task(void)
{
    if (s_rx_task_started || s_uart_queue == nullptr) {
        return;
    }
    BaseType_t ret = xTaskCreatePinnedToCore(uart_event_task, "uart_car_rx",
                                             UART_RX_TASK_STACK, nullptr,
                                             UART_RX_TASK_PRIO, nullptr, 1);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "failed to create uart_event_task");
        return;
    }
    s_rx_task_started = true;
    ESP_LOGI(TAG, "uart_event_task started");
}

void uart2_init(void)
{
    if (s_inited) {
        // 已初始化过，确保接收任务存在（例如上次任务创建失败）
        start_rx_task();
        return;
    }

    uart_config_t uart_cfg = {};
    uart_cfg.baud_rate = UART2_CAR_BAUD_RATE;
    uart_cfg.data_bits = UART_DATA_8_BITS;
    uart_cfg.parity = UART_PARITY_DISABLE;
    uart_cfg.stop_bits = UART_STOP_BITS_1;
    uart_cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    uart_cfg.source_clk = UART_SCLK_DEFAULT;

    if (s_ack_sem == nullptr) {
        s_ack_sem = xSemaphoreCreateBinary();
        if (s_ack_sem == nullptr) {
            ESP_LOGE(TAG, "failed to create ack semaphore");
            return;
        }
    }

    ESP_ERROR_CHECK(uart_param_config(UART2_CAR_UART_NUM, &uart_cfg));
    ESP_ERROR_CHECK(uart_set_pin(UART2_CAR_UART_NUM,
                                 UART2_CAR_TX_GPIO, UART2_CAR_RX_GPIO,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_driver_install(UART2_CAR_UART_NUM,
                                        UART_RX_BUF_SIZE, UART_TX_BUF_SIZE,
                                        UART_EVENT_QUEUE_SIZE, &s_uart_queue, 0));

    select_io_init();
    s_inited = true;

    // 接收任务收敛到 init 内部，避免调用方只初始化却不收数据
    start_rx_task();

    ESP_LOGI(TAG, "UART2 ready: %d 8N1 TX=%d RX=%d",
             UART2_CAR_BAUD_RATE, UART2_CAR_TX_GPIO, UART2_CAR_RX_GPIO);
}

bool uart2_send_stop(void)
{
    // stop 不带 req_id，直接走本地停止链
    return send_intent("stop", nullptr, nullptr);
}

bool uart2_send_intent(const char *intent, const char *args_json)
{
    if (intent != nullptr && strcmp(intent, "stop") == 0) {
        return uart2_send_stop();
    }
    std::string req_id = make_req_id();
    return send_intent(intent, args_json, req_id.c_str());
}

bool uart2_send_intent_wait(const char *intent, const char *args_json,
                            uint32_t timeout_ms, bool *ack_ok,
                            char *msg, size_t msg_len)
{
    if (intent == nullptr || intent[0] == '\0') {
        return false;
    }
    // 多条等待型命令串行执行，避免 ACK 串号
    std::lock_guard<std::mutex> exchange_lock(s_exchange_mutex);
    if (s_ack_sem == nullptr) {
        return false;
    }

    bool is_stop = (strcmp(intent, "stop") == 0);
    // stop 的应答固定为 ack="stop"，其余命令用 req_id 匹配
    std::string req_id = is_stop ? std::string("stop") : make_req_id();

    // 清掉可能残留的信号，再登记本次请求
    xSemaphoreTake(s_ack_sem, 0);
    {
        std::lock_guard<std::mutex> lock(s_pending_mutex);
        s_pending_req_id = req_id;
        s_pending_msg.clear();
        s_pending_ok = false;
        s_has_pending = true;
    }

    bool sent = is_stop ? uart2_send_stop()
                        : send_intent(intent, args_json, req_id.c_str());
    if (!sent) {
        std::lock_guard<std::mutex> lock(s_pending_mutex);
        s_has_pending = false;
        return false;
    }

    if (xSemaphoreTake(s_ack_sem, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        std::lock_guard<std::mutex> lock(s_pending_mutex);
        if (s_pending_req_id == req_id) {
            s_has_pending = false;
        }
        ESP_LOGW(TAG, "ack timeout: %s (%lu ms)", req_id.c_str(),
                 static_cast<unsigned long>(timeout_ms));
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(s_pending_mutex);
        if (ack_ok != nullptr) {
            *ack_ok = s_pending_ok;
        }
        if (msg != nullptr && msg_len > 0) {
            snprintf(msg, msg_len, "%s", s_pending_msg.c_str());
        }
    }
    return true;
}

bool uart2_send_motion(const char *intent, float duration_sec)
{
    if (intent == nullptr ||
        (strcmp(intent, "forward") != 0 && strcmp(intent, "back") != 0)) {
        ESP_LOGE(TAG, "invalid motion intent");
        return false;
    }
    if (duration_sec < MOTION_MIN_SEC) {
        duration_sec = MOTION_MIN_SEC;
    } else if (duration_sec > MOTION_MAX_SEC) {
        duration_sec = MOTION_MAX_SEC;
    }

    cJSON *args = cJSON_CreateObject();
    if (args == nullptr) {
        return false;
    }
    cJSON_AddNumberToObject(args, "duration", duration_sec);
    char *text = cJSON_PrintUnformatted(args);
    cJSON_Delete(args);
    if (text == nullptr) {
        return false;
    }
    bool ok = uart2_send_intent(intent, text);
    cJSON_free(text);
    return ok;
}

bool uart2_send_turn(const char *intent, int angle_deg)
{
    if (intent == nullptr ||
        (strcmp(intent, "left") != 0 && strcmp(intent, "right") != 0)) {
        ESP_LOGE(TAG, "invalid turn intent");
        return false;
    }
    if (angle_deg < TURN_MIN_DEG) {
        angle_deg = TURN_MIN_DEG;
    } else if (angle_deg > TURN_MAX_DEG) {
        angle_deg = TURN_MAX_DEG;
    }

    cJSON *args = cJSON_CreateObject();
    if (args == nullptr) {
        return false;
    }
    cJSON_AddNumberToObject(args, "angle", angle_deg);
    char *text = cJSON_PrintUnformatted(args);
    cJSON_Delete(args);
    if (text == nullptr) {
        return false;
    }
    bool ok = uart2_send_intent(intent, text);
    cJSON_free(text);
    return ok;
}

bool uart2_send_goto_place(const char *name)
{
    if (name == nullptr || name[0] == '\0') {
        ESP_LOGE(TAG, "empty place name");
        return false;
    }

    cJSON *args = cJSON_CreateObject();
    if (args == nullptr) {
        return false;
    }
    cJSON_AddStringToObject(args, "name", name);
    char *text = cJSON_PrintUnformatted(args);
    cJSON_Delete(args);
    if (text == nullptr) {
        return false;
    }
    bool ok = uart2_send_intent("goto_place", text);
    cJSON_free(text);
    return ok;
}

void uart2_set_ack_callback(uart2_ack_callback_t callback)
{
    s_ack_callback.store(callback);
}

