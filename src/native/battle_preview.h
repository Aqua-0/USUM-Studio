#pragma once
#include "core/binary.h"
#include <functional>
#include <optional>

namespace studio::sequence {
class Preview {
    std::intptr_t server = -1, peer = -1;
    std::string lines;
    Bytes pending, replay;
    std::size_t sent = 0;
    bool initialized = false;
    void disconnect();
    static Bytes frame(std::string tag, View body);

  public:
    Preview() = default;
    Preview(const Preview &) = delete;
    ~Preview();
    bool listening() const {
        return server != -1;
    }
    bool connected() const {
        return peer != -1;
    }
    bool busy() const {
        return !pending.empty() || !replay.empty();
    }
    std::string status = "Offline";
    int paused = -1;
    void listen_for_plugin(bool lan);
    void close();
    void poll(const std::function<void(const std::string &)> &event);
    void send(const std::string &tag, View body);
    void control(const std::string &tag, int value = -1);
    void retest(View data, bool fixed, int stop);
};
}
