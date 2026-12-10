#pragma once
#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>
#include <map>
#include <deque>
#include <stdexcept>
#include <algorithm>

using String = std::string;
size_t strlcpy(char *out, const char *in, size_t cap) {
    size_t n = strlen(in);
    if (cap) { memcpy(out, in, std::min(n, cap - 1)); out[std::min(n, cap - 1)] = 0; }
    return n;
}
struct SerialFake {
    template<class... T> void printf(const char *, T...) {}
    template<class T> void print(T) {}
    template<class T> void println(T) {}
} Serial;
uint32_t clockMs = 10000;
uint32_t millis() { return clockMs; }
uint32_t esp_random() { static uint32_t n = 0; return ++n; }
void configTime(int, int, const char *, const char *) {}
constexpr int WL_CONNECTED = 3, WIFI_STA = 1;
struct WiFiFake {
    int connected = WL_CONNECTED;
    int status() { return connected; }
    void mode(int) {}
    void setAutoReconnect(bool) {}
    void begin(const char *, const char *) {}
    void reconnect() {}
} WiFi;
struct WiFiClientSecure {
    void setCACert(const char *) {}
    void setHandshakeTimeout(int) {}
};
struct Reply { int status; String body; };
struct Call { String method, url, body; };
std::deque<Reply> replies;
std::vector<Call> calls;
struct HTTPClient {
    String url, response;
    void setConnectTimeout(int) {}
    void setTimeout(int) {}
    void useHTTP10(bool) {}
    bool begin(WiFiClientSecure &, const String &value) { url = value; return true; }
    void addHeader(const char *, const char *) {}
    int sendRequest(const char *method, uint8_t *body = nullptr, size_t size = 0) {
        assert(!replies.empty());
        calls.push_back({method, url, body ? String((char *)body, size) : ""});
        Reply reply = replies.front(); replies.pop_front(); response = reply.body;
        return reply.status;
    }
    String getString() { return response; }
    void end() {}
};
struct Preferences {
    bool fail = false;
    std::map<std::string, std::vector<unsigned char>> blobs;
    bool begin(const char *, bool) { return true; }
    size_t putBytes(const char *key, const void *data, size_t size) {
        if (fail) return 0;
        const auto *p = (const unsigned char *)data;
        blobs[key].assign(p, p + size); return size;
    }
    size_t getBytesLength(const char *key) { return blobs[key].size(); }
    size_t getBytes(const char *key, void *out, size_t size) {
        const auto &blob = blobs[key];
        assert(size == blob.size()); memcpy(out, blob.data(), size); return size;
    }
};
struct Queue { size_t size; std::deque<std::vector<unsigned char>> items; };
using QueueHandle_t = Queue *;
constexpr int pdTRUE = 1, pdPASS = 1, portMAX_DELAY = -1;
struct WorkerDone {};
QueueHandle_t xQueueCreate(int, size_t size) { return new Queue{size, {}}; }
int xQueueSend(QueueHandle_t queue, const void *item, int) {
    const auto *p = (const unsigned char *)item;
    queue->items.emplace_back(p, p + queue->size); return pdTRUE;
}
int xQueueReceive(QueueHandle_t queue, void *out, int wait) {
    if (queue->items.empty()) {
        if (wait == portMAX_DELAY) throw WorkerDone();
        return 0;
    }
    memcpy(out, queue->items.front().data(), queue->size);
    queue->items.pop_front(); return pdTRUE;
}
int xTaskCreate(void (*)(void *), const char *, int, void *, int, void *) { return pdPASS; }
bool dirty = false;
enum class Mood { Happy, Idle };
void setToast(const char *) {}
void react(Mood) {}
