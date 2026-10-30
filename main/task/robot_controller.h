#ifndef __ROBOT_CONTROLLER_H__
#define __ROBOT_CONTROLLER_H__

#include "sdkconfig.h"

#include "application.h"
#include "mcp_server.h"
#include "robot_link.h"
#include "robot_link_uart.h"

#if CONFIG_ROBOT_LINK_USE_MQTT
#include "robot_link_mqtt.h"
#endif

#include <cJSON.h>
#include <esp_log.h>

#include <memory>
#include <string>

// 小车自然语言控制：MCP 工具和离线命令都映射为 RobotLink::SendIntent()，
// 具体走 UART 还是 MQTT 由 CONFIG_ROBOT_LINK_USE_MQTT 编译期决定。
class RobotController
{
private:
    static constexpr const char* TAG = "RobotController";

    std::unique_ptr<RobotLink> link_;

    static std::string MakeResult(bool sent, const std::string& message)
    {
        cJSON* root = cJSON_CreateObject();
        if (root == nullptr) {
            return std::string("{\"sent\":false,\"msg\":\"internal error\"}");
        }
        cJSON_AddBoolToObject(root, "sent", sent);
        cJSON_AddStringToObject(root, "msg", message.c_str());
        char* text = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        if (text == nullptr) {
            return std::string("{\"sent\":false,\"msg\":\"internal error\"}");
        }
        std::string result(text);
        cJSON_free(text);
        return result;
    }

    std::string SendResult(const char* command, bool sent) const
    {
        if (!sent) {
            return MakeResult(false,
                std::string(command) + " command was not sent; check " +
                link_->Name() + " link");
        }
        return MakeResult(true,
            std::string(command) + " command sent via " + link_->Name());
    }

    static std::string MotionArgs(int duration_sec)
    {
        return "{\"duration\":" + std::to_string(duration_sec) + "}";
    }

    static std::string TurnArgs(int angle_deg)
    {
        return "{\"angle\":" + std::to_string(angle_deg) + "}";
    }

    static std::string PlaceArgs(const std::string& name)
    {
        cJSON* root = cJSON_CreateObject();
        if (root == nullptr) {
            return "{}";
        }
        cJSON_AddStringToObject(root, "name", name.c_str());
        char* text = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        if (text == nullptr) {
            return "{}";
        }
        std::string result(text);
        cJSON_free(text);
        return result;
    }

    static std::string NormalizeMoveIntent(const std::string& raw)
    {
        if (raw == "forward" || raw == "前进") {
            return "forward";
        }
        if (raw == "back" || raw == "backward" || raw == "后退") {
            return "back";
        }
        if (raw == "left" || raw == "左转") {
            return "left";
        }
        if (raw == "right" || raw == "右转") {
            return "right";
        }
        return "";
    }

    static std::string ExtractPlaceName(const std::string& text)
    {
        for (const char* prefix : {"前往", "去", "到"}) {
            std::string p(prefix);
            if (text.rfind(p, 0) == 0 && text.size() > p.size()) {
                return text.substr(p.size());
            }
        }
        return text;
    }

    // ACK 来自 UART 接收任务或 MQTT 事件任务，不能阻塞
    static void OnAck(const std::string& req_id, bool ok, const std::string& msg)
    {
        ESP_LOGI(TAG, "ack=%s ok=%d msg=%s",
                 req_id.c_str(), ok ? 1 : 0, msg.c_str());
        if (ok) {
            return;
        }

        std::string text = msg.empty() ? "car command failed" : msg;
        Application::GetInstance().Schedule([text]() {
            Application::GetInstance().Alert("小车", text.c_str());
        });
    }

    // 离线命令回调运行在主任务，只做发送，不能阻塞
    void RegisterOfflineCommandHandlers()
    {
        Application::GetInstance().RegisterCommandHandler(
            [this](const std::string& text, const std::string& action) {
                if (action == "stop") {
                    link_->SendIntent("stop", "");
                } else if (action == "forward" || action == "back") {
                    link_->SendIntent(action, MotionArgs(1));
                } else if (action == "left" || action == "right") {
                    link_->SendIntent(action, TurnArgs(90));
                } else if (action == "home") {
                    link_->SendIntent("home", "");
                } else if (action == "goto_place") {
                    std::string name = ExtractPlaceName(text);
                    if (!name.empty()) {
                        link_->SendIntent("goto_place", PlaceArgs(name));
                    }
                } else if (action == "patrol_start" || action == "patrol_stop") {
                    link_->SendIntent(action, "");
                } else {
                    ESP_LOGW(TAG, "unknown offline action: %s", action.c_str());
                }
            });
    }

    void RegisterMcpTools()
    {
        auto& mcp_server = McpServer::GetInstance();

        mcp_server.AddTool("car.stop",
            "Stop the robot car immediately. Highest priority: cancels patrol, "
            "navigation and any manual motion, and clears pending movement.\n"
            "Use this tool for stop requests such as 'stop', '停下', '停车', "
            "'别动', or when the user wants to cancel the previous movement.\n"
            "Args: none.\n"
            "Return: JSON with `sent` (bool) and `msg` (string).",
            PropertyList(),
            [this](const PropertyList& properties) -> ReturnValue {
                (void)properties;
                return SendResult("stop", link_->SendIntent("stop", ""));
            });

        mcp_server.AddTool("car.move",
            "Move the robot car for a short bounded motion. Use this tool for "
            "forward, backward, turn left or turn right requests.\n"
            "Args:\n"
            "  `intent`: one of `forward`, `back`, `left`, `right`.\n"
            "  `duration`: seconds, 1-3, optional, default 1, used by forward/back.\n"
            "  `angle`: degrees, 1-180, optional, default 90, used by left/right.\n"
            "Return: JSON with `sent` (bool) and `msg` (string). The robot limits "
            "speed and stops automatically; the actual result is reported asynchronously.\n"
            "Do not use this tool for stop, home, named places or patrol.",
            PropertyList({
                Property("intent", kPropertyTypeString),
                Property("duration", kPropertyTypeInteger, 1, 1, 3),
                Property("angle", kPropertyTypeInteger, 90, 1, 180),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                std::string intent = NormalizeMoveIntent(
                    properties["intent"].value<std::string>());
                if (intent.empty()) {
                    return MakeResult(false,
                        "invalid intent, use forward/back/left/right");
                }

                int duration = properties["duration"].value<int>();
                int angle = properties["angle"].value<int>();
                std::string args = (intent == "forward" || intent == "back")
                    ? MotionArgs(duration)
                    : TurnArgs(angle);
                return SendResult(intent.c_str(),
                                  link_->SendIntent(intent, args));
            });

        mcp_server.AddTool("car.go_home",
            "Send the robot back to its mapping origin/home. Use when the user "
            "asks to go home, return, or '回原点'. Requires localization; the robot "
            "may reject the command if localization is unavailable.\n"
            "Args: none.\n"
            "Return: JSON with `sent` (bool) and `msg` (string); rejection reasons "
            "arrive asynchronously.",
            PropertyList(),
            [this](const PropertyList& properties) -> ReturnValue {
                (void)properties;
                return SendResult("home", link_->SendIntent("home", ""));
            });

        mcp_server.AddTool("car.goto_place",
            "Navigate to a named place from the robot's saved place table. Use "
            "when the user asks to go to a named location such as '充电位' or "
            "'会议室'.\n"
            "Args:\n"
            "  `name`: exact place name, non-empty.\n"
            "Never invent coordinates or place names; if the name is unclear, ask "
            "the user first.\n"
            "Return: JSON with `sent` (bool) and `msg` (string); rejection reasons "
            "arrive asynchronously.",
            PropertyList({
                Property("name", kPropertyTypeString),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                std::string name = properties["name"].value<std::string>();
                if (name.empty()) {
                    return MakeResult(false, "place name is empty");
                }
                return SendResult("goto_place",
                                  link_->SendIntent("goto_place", PlaceArgs(name)));
            });

        mcp_server.AddTool("car.patrol",
            "Start or stop the robot patrol. Use when the user asks to start "
            "patrol ('开始巡逻') or stop patrol ('停止巡逻').\n"
            "Args:\n"
            "  `start`: true to start patrol, false to stop.\n"
            "Return: JSON with `sent` (bool) and `msg` (string).",
            PropertyList({
                Property("start", kPropertyTypeBoolean),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                bool start = properties["start"].value<bool>();
                const char* intent = start ? "patrol_start" : "patrol_stop";
                return SendResult(intent, link_->SendIntent(intent, ""));
            });
    }

public:
    RobotController()
    {
#if CONFIG_ROBOT_LINK_USE_MQTT
        link_ = std::make_unique<MqttRobotLink>();
#else
        link_ = std::make_unique<UartRobotLink>();
#endif
        link_->SetAckCallback(OnAck);
        if (!link_->Start()) {
            ESP_LOGE(TAG, "failed to start %s link", link_->Name());
        }

#ifdef CONFIG_USE_OFFLINE_COMMANDS
        RegisterOfflineCommandHandlers();
#endif
        RegisterMcpTools();
    }
};

// 兼容旧名字
using UARTController = RobotController;

#endif // __ROBOT_CONTROLLER_H__
