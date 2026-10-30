#include "robot_link_mqtt.h"

#if CONFIG_ROBOT_LINK_USE_MQTT

#include "board.h"
#include "settings.h"

#include <cJSON.h>
#include <esp_log.h>
#include <esp_mac.h>

#include <mqtt.h>

#include <cstdio>
#include <cstring>
#include <ctime>

#define TAG "MqttRobotLink"

namespace {

std::string Trim(const std::string& value)
{
    size_t begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return "";
    }
    size_t end = value.find_last_not_of(" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

std::string MakeIdFromMac()
{
    uint8_t mac[6] = {};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        return "esp32s3-car";
    }
    char buffer[32];
    snprintf(buffer, sizeof(buffer), "esp32s3-%02x%02x%02x",
             mac[3], mac[4], mac[5]);
    return buffer;
}

} // namespace

MqttRobotLink::MqttRobotLink()
{
    prefix_ = CONFIG_ROBOT_MQTT_TOPIC_PREFIX;
    device_id_ = CONFIG_ROBOT_MQTT_DEVICE_ID;
    client_id_ = CONFIG_ROBOT_MQTT_CLIENT_ID;

    if (prefix_.empty()) {
        prefix_ = "robot/car01";
    }
    if (device_id_.empty()) {
        device_id_ = MakeIdFromMac();
    }
    if (client_id_.empty()) {
        client_id_ = MakeIdFromMac();
    }
}

MqttRobotLink::~MqttRobotLink() = default;

bool MqttRobotLink::Start()
{
    if (task_ != nullptr) {
        return true;
    }
    BaseType_t ret = xTaskCreate(&MqttRobotLink::TaskEntry, "car_mqtt", 6144,
                                 this, 5, &task_);
    if (ret != pdPASS) {
        task_ = nullptr;
        ESP_LOGE(TAG, "failed to create mqtt task");
        return false;
    }
    return true;
}

void MqttRobotLink::TaskEntry(void* arg)
{
    static_cast<MqttRobotLink*>(arg)->Run();
    vTaskDelete(nullptr);
}

void MqttRobotLink::Run()
{
    // 等 Board/Network 构造完成，避免在板卡构造期间重入单例
    vTaskDelay(pdMS_TO_TICKS(1000));

    bool ever_connected = false;
    while (true) {
        if (mqtt_ == nullptr) {
            auto network = Board::GetInstance().GetNetwork();
            if (network == nullptr) {
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
            mqtt_ = network->CreateMqtt(1);
            if (mqtt_ == nullptr) {
                ESP_LOGE(TAG, "failed to create mqtt client");
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }

            mqtt_->SetKeepAlive(60);
            mqtt_->OnConnected([this]() {
                broker_connected_ = true;
                needs_subscribe_ = true;
                ESP_LOGI(TAG, "broker connected");
            });
            mqtt_->OnDisconnected([this]() {
                broker_connected_ = false;
                car_online_ = false;
                ESP_LOGW(TAG, "broker disconnected");
            });
            mqtt_->OnMessage([this](const std::string& topic,
                                    const std::string& payload) {
                HandleMessage(topic, payload);
            });
            mqtt_->OnError([](const std::string& error) {
                ESP_LOGW(TAG, "mqtt error: %s", error.c_str());
            });
        }

        if (mqtt_->IsConnected()) {
            ever_connected = true;
        } else if (!ever_connected) {
            if (!mqtt_->Connect(CONFIG_ROBOT_MQTT_BROKER, CONFIG_ROBOT_MQTT_PORT,
                                client_id_, CONFIG_ROBOT_MQTT_USERNAME,
                                CONFIG_ROBOT_MQTT_PASSWORD)) {
                ESP_LOGW(TAG, "connect failed, retrying");
            }
        }

        if (broker_connected_.load() && needs_subscribe_.exchange(false)) {
            SubscribeTopics();
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void MqttRobotLink::SubscribeTopics()
{
    if (mqtt_ == nullptr) {
        return;
    }
    mqtt_->Subscribe(prefix_ + "/result", 1);
    mqtt_->Subscribe(prefix_ + "/presence", 1);
    ESP_LOGI(TAG, "subscribed %s/result and %s/presence",
             prefix_.c_str(), prefix_.c_str());
}

bool MqttRobotLink::SendIntent(const std::string& intent,
                               const std::string& args_json)
{
    if (mqtt_ == nullptr || !broker_connected_.load()) {
        return false;
    }
    if (intent.empty()) {
        return false;
    }

    uint32_t seq = NextSeq();
    std::string req_id = device_id_ + "-" + std::to_string(seq);

    cJSON* root = cJSON_CreateObject();
    if (root == nullptr) {
        return false;
    }
    cJSON_AddStringToObject(root, "dev", device_id_.c_str());
    cJSON_AddNumberToObject(root, "ts", static_cast<double>(time(nullptr)));
    cJSON_AddNumberToObject(root, "seq", seq);
    cJSON_AddStringToObject(root, "req_id", req_id.c_str());

    if (intent == "stop") {
        cJSON_AddStringToObject(root, "action", "stop");
        cJSON* empty_args = cJSON_CreateObject();
        if (empty_args != nullptr) {
            cJSON_AddItemToObject(root, "args", empty_args);
        }
    } else {
        cJSON_AddStringToObject(root, "action", "intent");

        cJSON* args = cJSON_CreateObject();
        if (args == nullptr) {
            cJSON_Delete(root);
            return false;
        }
        cJSON_AddStringToObject(args, "intent", intent.c_str());

        cJSON* inner = nullptr;
        if (!args_json.empty()) {
            inner = cJSON_Parse(args_json.c_str());
            if (inner == nullptr) {
                ESP_LOGE(TAG, "invalid args json: %s", args_json.c_str());
                cJSON_Delete(args);
                cJSON_Delete(root);
                return false;
            }
        } else {
            inner = cJSON_CreateObject();
        }
        cJSON_AddItemToObject(args, "args", inner);
        cJSON_AddItemToObject(root, "args", args);
    }

    char* text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (text == nullptr) {
        return false;
    }

    bool ok = mqtt_->Publish(prefix_ + "/task", std::string(text), 1);
    if (ok) {
        ESP_LOGI(TAG, "TX %s", text);
    } else {
        ESP_LOGW(TAG, "publish failed: %s", text);
    }
    cJSON_free(text);
    return ok;
}

bool MqttRobotLink::IsOnline() const
{
    return car_online_.load();
}

void MqttRobotLink::SetAckCallback(AckCallback callback)
{
    ack_callback_ = std::move(callback);
}

void MqttRobotLink::HandleMessage(const std::string& topic,
                                  const std::string& payload)
{
    if (topic == prefix_ + "/result") {
        HandleResult(payload);
    } else if (topic == prefix_ + "/presence") {
        HandlePresence(payload);
    }
}

void MqttRobotLink::HandleResult(const std::string& payload)
{
    cJSON* root = cJSON_Parse(payload.c_str());
    if (root == nullptr) {
        ESP_LOGW(TAG, "invalid result json: %s", payload.c_str());
        return;
    }

    cJSON* req_id = cJSON_GetObjectItem(root, "req_id");
    cJSON* ok = cJSON_GetObjectItem(root, "ok");
    cJSON* msg = cJSON_GetObjectItem(root, "msg");

    std::string req_id_value = cJSON_IsString(req_id) ? req_id->valuestring : "";
    bool ok_value = cJSON_IsTrue(ok);
    std::string msg_value = cJSON_IsString(msg) ? msg->valuestring : "";

    ESP_LOGI(TAG, "RX result req_id=%s ok=%d msg=%s",
             req_id_value.c_str(), ok_value ? 1 : 0, msg_value.c_str());

    if (ack_callback_) {
        ack_callback_(req_id_value, ok_value, msg_value);
    }
    cJSON_Delete(root);
}

void MqttRobotLink::HandlePresence(const std::string& payload)
{
    std::string state = Trim(payload);
    car_online_ = (state == "online");
    ESP_LOGI(TAG, "presence: %s", state.c_str());
}

uint32_t MqttRobotLink::NextSeq()
{
    std::lock_guard<std::mutex> lock(seq_mutex_);
    Settings settings("robot_mqtt", true);
    int32_t next = settings.GetInt("seq", 0) + 1;
    settings.SetInt("seq", next);
    return static_cast<uint32_t>(next);
}

#endif // CONFIG_ROBOT_LINK_USE_MQTT
