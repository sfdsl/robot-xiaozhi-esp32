#ifndef __ROBOT_LINK_MQTT_H__
#define __ROBOT_LINK_MQTT_H__

#include "sdkconfig.h"

#if CONFIG_ROBOT_LINK_USE_MQTT

#include "robot_link.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

class Mqtt;

// MQTT 传输实现：robot/car01/task 下发，result/presence 上行
class MqttRobotLink : public RobotLink
{
public:
    MqttRobotLink();
    ~MqttRobotLink() override;

    bool Start() override;

    bool SendIntent(const std::string& intent,
                    const std::string& args_json) override;

    bool IsOnline() const override;

    void SetAckCallback(AckCallback callback) override;

    const char* Name() const override
    {
        return "mqtt";
    }

private:
    static void TaskEntry(void* arg);
    void Run();

    void HandleMessage(const std::string& topic, const std::string& payload);
    void HandleResult(const std::string& payload);
    void HandlePresence(const std::string& payload);
    void SubscribeTopics();

    uint32_t NextSeq();

    std::unique_ptr<Mqtt> mqtt_;
    TaskHandle_t task_ = nullptr;

    AckCallback ack_callback_;
    std::atomic<bool> broker_connected_{false};
    std::atomic<bool> car_online_{false};
    std::atomic<bool> needs_subscribe_{false};
    std::mutex seq_mutex_;

    std::string prefix_;
    std::string device_id_;
    std::string client_id_;
};

#endif // CONFIG_ROBOT_LINK_USE_MQTT

#endif // __ROBOT_LINK_MQTT_H__
