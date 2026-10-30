#ifndef __ROBOT_LINK_H__
#define __ROBOT_LINK_H__

#include <functional>
#include <string>

// 小车控制传输抽象：编译期在 UART / MQTT 之间二选一。
// SendIntent 只负责把命令发出去，执行结果通过 AckCallback 异步回调。
class RobotLink
{
public:
    using AckCallback = std::function<void(const std::string& req_id,
                                           bool ok,
                                           const std::string& msg)>;

    virtual ~RobotLink() = default;

    virtual bool Start() = 0;

    // intent: stop / forward / back / left / right / home /
    //         goto_place / patrol_start / patrol_stop
    // args_json: 可选参数 JSON，如 {"duration":1.5}，无参数传空字符串
    virtual bool SendIntent(const std::string& intent,
                            const std::string& args_json) = 0;

    // MQTT 下表示 presence 是否为 online；UART 没有在线状态，返回 true
    virtual bool IsOnline() const = 0;

    virtual void SetAckCallback(AckCallback callback) = 0;

    virtual const char* Name() const = 0;
};

#endif // __ROBOT_LINK_H__
