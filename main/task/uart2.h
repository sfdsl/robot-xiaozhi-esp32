#ifndef _UART2_H_
#define _UART2_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/uart.h"

#ifdef __cplusplus
extern "C" {
#endif

// UART2 与 RK3588 之间的离线控制链路（NDJSON，一行一条 JSON）
#define UART2_CAR_UART_NUM   UART_NUM_2
#define UART2_CAR_BAUD_RATE  115200
#define UART2_CAR_TX_GPIO    GPIO_NUM_19
#define UART2_CAR_RX_GPIO    GPIO_NUM_20

// 单条帧上限（含换行），见《ESP32S3_离线控制命令.md》1.2 节
#define UART2_CMD_MAX_LEN    512

// ACK 回调，在 UART2 接收任务中执行；切勿阻塞，
// 也不要在此回调里调用 uart2_send_intent_wait（会等待同一接收任务，造成死锁）
typedef void (*uart2_ack_callback_t)(const char *ack, bool ok, const char *msg);

/**
 * @brief 初始化 UART2（115200 8N1，无流控），安装事件队列，
 *        并在内部创建 uart_event_task。重复调用安全。
 */
void uart2_init(void);


/**
 * @brief 发送 stop。最高优先级，不带 req_id。
 * @return true 表示写入串口成功
 */
bool uart2_send_stop(void);

/**
 * @brief 发送任意 intent，自动生成 req_id。
 * @param intent    词表内意图，如 forward/back/left/right/home/goto_place/patrol_start/patrol_stop
 * @param args_json 可选参数 JSON，如 "{\"duration\":1.5}"，无参数传 NULL
 * @return true 表示写入串口成功
 */
bool uart2_send_intent(const char *intent, const char *args_json);

/**
 * @brief 发送意图并等待 ack 匹配 req_id。
 * @param timeout_ms 等待超时
 * @param ack_ok     输出机器人返回的 ok，可为 NULL
 * @param msg        输出机器人返回的 msg，可为 NULL
 * @param msg_len    输出缓冲区长度
 * @return true 表示收到匹配的 ACK；false 表示发送失败或等待超时。
 *         收到 ACK 但 ack_ok=false 时返回 true，调用方应播报 msg 且不要自动重试。
 */
bool uart2_send_intent_wait(const char *intent, const char *args_json,
                            uint32_t timeout_ms, bool *ack_ok,
                            char *msg, size_t msg_len);

/**
 * @brief 前进/后退，duration 会被限制在 0.1~3.0 秒。
 */
bool uart2_send_motion(const char *intent, float duration_sec);

/**
 * @brief 左转/右转，angle 会被限制在 1~180 度。
 */
bool uart2_send_turn(const char *intent, int angle_deg);

/**
 * @brief 去地点表中的地点。
 */
bool uart2_send_goto_place(const char *name);

/**
 * @brief 注册 ACK 回调（可重复注册，传 NULL 取消）。
 */
void uart2_set_ack_callback(uart2_ack_callback_t callback);

#ifdef __cplusplus
}
#endif

#endif // _UART2_H_
