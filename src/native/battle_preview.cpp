#include "native/battle_preview.h"
#include "formats/sequence_limits.h"
#ifdef _WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#endif
#include <charconv>

namespace studio::sequence {
namespace {
#ifdef _WIN32
using Handle = SOCKET;
constexpr auto invalid = INVALID_SOCKET;
bool would_block() {
    return WSAGetLastError() == WSAEWOULDBLOCK;
}
bool nonblocking(Handle h) {
    u_long flag = 1;
    return ioctlsocket(h, FIONBIO, &flag) == 0;
}
void release(Handle h) {
    closesocket(h);
}
constexpr int flags = 0;
#else
using Handle = int;
constexpr int invalid = -1;
bool would_block() {
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR;
}
bool nonblocking(Handle h) {
    return fcntl(h, F_SETFL, O_NONBLOCK) != -1;
}
void release(Handle h) {
    ::close(h);
}
constexpr int flags = MSG_NOSIGNAL;
#endif
void number(Bytes &body, unsigned n) {
    for (int shift : {24, 16, 8, 0})
        body.push_back(std::uint8_t(n >> shift));
}
}
Preview::~Preview() {
    close();
}
void Preview::disconnect() {
    if (connected())
        release(Handle(peer));
    peer = -1;
    pending.clear();
    replay.clear();
    lines.clear();
    sent = 0;
    paused = -1;
    status = "Waiting for the battle plugin";
}
void Preview::close() {
    disconnect();
    if (listening())
        release(Handle(server));
    server = -1;
#ifdef _WIN32
    if (initialized)
        WSACleanup();
#endif
    initialized = false;
    status = "Offline";
}
void Preview::listen_for_plugin(bool lan) {
    close();
#ifdef _WIN32
    WSADATA w{};
    require(WSAStartup(MAKEWORD(2, 2), &w) == 0, "Cannot start Windows sockets");
    initialized = true;
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(4834);
    addr.sin_addr.s_addr = htonl(lan ? INADDR_ANY : INADDR_LOOPBACK);
    auto s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == invalid || !nonblocking(s) ||
        ::bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || listen(s, 1) != 0) {
        if (s != invalid)
            release(s);
        close();
        throw std::runtime_error("Cannot listen on TCP 4834. Close any other preview listener.");
    }
    server = std::intptr_t(s);
    status = "Waiting for the battle plugin";
}
Bytes Preview::frame(std::string tag, View body) {
    require(tag.size() == 4 && body.size() <= preview_capacity + stop_frame_bytes,
            "Invalid preview message");
    Bytes packet(tag.begin(), tag.end());
    number(packet, narrow(body.size()));
    append(packet, body);
    return packet;
}
void Preview::send(const std::string &tag, View body) {
    require(connected(), "Connect a battle plugin first");
    if (tag == "EXIT")
        replay.clear();
    require(!busy(), "A preview request is pending");
    pending = frame(tag, body);
    sent = 0;
}
void Preview::control(const std::string &tag, int value) {
    Bytes body;
    if (value >= 0)
        number(body, unsigned(value));
    send(tag, body);
}
void Preview::retest(View data, bool fixed, int stop) {
    require(data.size() <= preview_capacity, "Preview slot holds 19,408 bytes");
    Bytes body;
    if (stop >= 0)
        number(body, unsigned(stop));
    append(body, data);
    auto message = frame(stop < 0 ? (fixed ? "EDTF" : "EDTM") : (fixed ? "BRKF" : "BRKM"), body);
    control("PLAY");
    replay = std::move(message);
}
void Preview::poll(const std::function<void(const std::string &)> &event) {
    if (!listening())
        return;
    if (!connected()) {
        auto p = accept(Handle(server), nullptr, nullptr);
        if (p == invalid)
            return;
        if (!nonblocking(p)) {
            release(p);
            return;
        }
        peer = std::intptr_t(p);
        status = "Connected";
    }
    if (!pending.empty()) {
        int n = int(::send(Handle(peer), reinterpret_cast<const char *>(pending.data() + sent),
                           int(pending.size() - sent), flags));
        if (n <= 0) {
            if (!n || !would_block())
                disconnect();
            return;
        }
        sent += std::size_t(n);
        if (sent == pending.size()) {
            pending.clear();
            sent = 0;
        }
    }
    char buffer[4096];
    int n = int(recv(Handle(peer), buffer, sizeof(buffer), 0));
    if (n <= 0) {
        if (!n || !would_block())
            disconnect();
        return;
    }
    lines.append(buffer, n);
    if (lines.size() > 16384) {
        disconnect();
        return;
    }
    for (auto end = lines.find('\n'); end != std::string::npos; end = lines.find('\n')) {
        auto line = lines.substr(0, end);
        lines.erase(0, end + 1);
        if (line.ends_with('\r'))
            line.pop_back();
        if (line.starts_with("Paused at frame "))
            std::from_chars(line.data() + 16, line.data() + line.size(), paused);
        if (line == "Playing" || line == "Preview finished" || line == "Battle resumed")
            paused = -1;
        if (!line.starts_with("SHEET ") && !line.starts_with("MOTION ") &&
            !line.starts_with("CONTENT "))
            status = line;
        if (!replay.empty() && pending.empty() &&
            (line == "Preview finished" || line == "No active preview")) {
            pending.swap(replay);
            sent = 0;
        }
        if (line.starts_with("Rejected") || line == "Waiting for next battle")
            replay.clear();
        event(line);
    }
}
}
