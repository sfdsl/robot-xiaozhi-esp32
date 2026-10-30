#ifndef __ROBOT_LINK_UART_H__
#define __ROBOT_LINK_UART_H__

#include "robot_link.h"
#include "task/uart2.h"

#include <utility>

// UART2 NDJSON 传输实现
class UartRobotLink : public RobotLink
{
public:
    bool Start() override
    {
        s_instance = this;
        uart2_set_ack_callback(&UartRobotLink::OnUartAck);
        uart2_init();
        started_ = true;
        return true;
    }

    bool SendIntent(const std::string& intent,
                    const std::string& args_json) override
    {
        if (!started_) {
            return false;
        }
        if (intent == "stop") {
            return uart2_send_stop();
        }
        return uart2_send_intent(intent.c_str(),
                                 args_json.empty() ? nullptr : args_json.c_str());
    }

    bool IsOnline() const override
    {
        // UART 没有 presence 机制，初始化完成即视为可用
        return started_;
    }

    void SetAckCallback(AckCallback callback) override
    {
        ack_callback_ = std::move(callback);
    }

    const char* Name() const override
    {
        return "uart";
    }

private:
    static void OnUartAck(const char* ack, bool ok, const char* msg)
    {
        if (s_instance != nullptr && s_instance->ack_callback_) {
            s_instance->ack_callback_(ack != nullptr ? ack : "",
                                      ok,
                                      msg != nullptr ? msg : "");
        }
    }

    inline static UartRobotLink* s_instance = nullptr;

    AckCallback ack_callback_;
    bool started_ = false;
};

#endif // __ROBOT_LINK_UART_H__
