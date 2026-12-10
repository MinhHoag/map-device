#pragma once
// Included by the BLE bridge. All calls are serialized with the session.
#include <xplat/noise/core/ServiceCodec.h>
#include <cJSON.h>
#include <memory>
#include "muse_reply.h"

namespace museChat {
using namespace musegadgets::noise::core;
enum class Phase { Closed, OpenControl, Register, AwaitRegister, Subscribe, AwaitSubscribe, Ready };
struct Workspace {
    uint8_t frame[4096], envelope[4096];
    char control[4096];
    static constexpr size_t queueCapacity = 8;
    char pending[queueCapacity][3801];
    uint8_t pendingHead, pendingCount;
    bool sendingPending, retryPending;
    uint32_t lastAttempt;
    ReplyReader reply;
    char answers[queueCapacity][sizeof(ReplyReader::answer)];
    uint8_t answerHead, answerCount;
};
static Workspace *work;
static Phase phase = Phase::Closed;
static bool transmitting;
static uint32_t controlBytes, controlSize;
static int64_t nextId = 3, requestId;
static uint32_t requestTime;
static int responseStatus;
static void queuedFrameSent(bool whole);
static int64_t subscriptionId;
static uint32_t subscribeTime;
static uint32_t lastSubscriptionReply;
static bool subscribed;
static char calendarKey[33];
static CalendarResult calendarResult = CalendarResult::Waiting;

static void finish(const char *status) {
    if (*calendarKey) {
        calendarResult = CalendarResult::CheckMuse;
        if (work->reply.complete) {
            Json receipt(cJSON_ParseWithOpts(work->reply.answer, nullptr, true), cJSON_Delete);
            const char *id = field(receipt.get(), "google_task_id");
            if (!strcmp(field(receipt.get(), "nachos_key"), calendarKey) &&
                *id && !strpbrk(id, "<> \t\r\n"))
                calendarResult = CalendarResult::Confirmed;
        }
        calendarKey[0] = 0;
    }
    requestId = 0;
    report(status);
}

static void frameSent(void *, bool whole)
{
    transmitting = false;
    queuedFrameSent(whole);
    if (!whole && *calendarKey) {
        // The SDK dropped the frame before its final fragment reached the stack.
        // The phone cannot process a partial service request.
        calendarKey[0] = 0;
        calendarResult = CalendarResult::Unsent;
        requestId = 0;
        report("Queued for Muse");
    }
}

static void publishReply() {
    if (work->reply.complete) {
        if (!*calendarKey) {
            size_t tail = (work->answerHead + work->answerCount) % work->queueCapacity;
            strcpy(work->answers[tail], work->reply.answer);
            ++work->answerCount;
        }
        finish("Muse replied");
    }
}

static char *takeAnswer()
{
    if (!work->answerCount) return nullptr;
    char *copy = strdup(work->answers[work->answerHead]);
    if (copy) {
        work->answerHead = (work->answerHead + 1) % work->queueCapacity;
        --work->answerCount;
    }
    return copy;
}

static bool sendFrame(ServiceFrameView &frame)
{
    if (transmitting) return false;
    auto encoded = EncodeServiceFrame(frame, work->frame);
    if (!encoded.ok()) return false;
    auto packet = EncodeServiceRequestEnvelope(ServiceType::Daemon,
        {work->frame, encoded.size()}, work->envelope);
    if (!packet.ok() || mgds_send(&session, work->envelope, packet.size()) != MGDS_OK) return false;
    transmitting = true;
    return true;
}

// A suspended phone can leave BLE connected. Require recent app-level evidence
// before handing a saved task to the session.
static bool readyForTask()
{
    return phase == Phase::Ready && subscribed && millis() - lastSubscriptionReply < 5000 &&
           !transmitting && !requestId;
}

static bool prepareForTask()
{
    if (readyForTask()) return true;
    if (phase != Phase::Ready || transmitting || requestId) return false;
    if (!subscribed && millis() - subscribeTime < 15000) return false;
    if (subscriptionId) {
        ServiceFrameView reset{};
        reset.stream_id = subscriptionId;
        reset.kind = ServiceFrameKind::Reset;
        reset.reset.code = ResetCode::Cancelled;
        if (!sendFrame(reset)) return false;
    }
    subscriptionId = 0;
    subscribed = false;
    phase = Phase::Subscribe;
    return false;
}

static void state(void *, uint8_t value, uint16_t)
{
    if (requestId) finish(*work->reply.user ? "Check reply in Muse" : "Delivery unknown");
    else if (phase == Phase::Ready && value != mg_session_state_open) report("Muse disconnected");
    requestId = 0;
    subscriptionId = 0;
    subscribed = false;
    controlBytes = controlSize = 0;
    transmitting = false;
    phase = value == mg_session_state_open ? Phase::OpenControl : Phase::Closed;
}

static void poll()
{
    if (requestId && millis() - requestTime >= 60000) {
        if (transmitting && (*calendarKey || work->sendingPending)) {
            mgds_send_abort(&session);
            frameSent(nullptr, false); // Abort releases the frame without a callback.
        } else finish(*work->reply.user ? "Check reply in Muse" : "Delivery unknown");
    }
    if (phase == Phase::AwaitSubscribe && millis() - subscribeTime >= 10000) {
        phase = Phase::Ready;
        report("Reply on phone");
    }
    if (transmitting) return;
    if (phase == Phase::Ready && !subscribed && !requestId && millis() - subscribeTime >= 15000) {
        prepareForTask();
        return;
    }
    ServiceFrameView frame{};
    frame.stream_id = 1;
    if (phase == Phase::OpenControl) {
        frame.kind = ServiceFrameKind::Request;
        frame.request.verb = "POST";
        frame.request.path = "/link-control";
        if (sendFrame(frame)) phase = Phase::Register;
    } else if (phase == Phase::Register) {
        uint8_t record[512];
        int n = snprintf(reinterpret_cast<char *>(record + 4), sizeof(record) - 4,
            R"({"type":"req","id":"nachos-reg","method":"link.register","params":{"node_id":"%s","display_name":"Nachos","platform":"esp32","version":"1","device_family":"gadget","model_id":"xiao-s3-sense","commands_v2":{}}})", nodeId);
        if (n <= 0 || size_t(n) >= sizeof(record) - 4) return;
        uint32_t length = n;
        memcpy(record, &length, 4); // Length-prefixed JSON, little-endian on the ESP32.
        frame.kind = ServiceFrameKind::BodyChunk;
        frame.body_chunk.data = {record, size_t(n) + 4};
        if (sendFrame(frame)) phase = Phase::AwaitRegister;
    } else if (phase == Phase::Subscribe) {
        HeaderView headers[] = {{"Content-Type", "application/json"}, {"Accept", "application/x-ndjson"}};
        frame.stream_id = nextId;
        frame.kind = ServiceFrameKind::Request;
        frame.request = {"POST", "/chat/subscribe", headers, {reinterpret_cast<const uint8_t *>("{}"), 2}, true};
        if (sendFrame(frame)) {
            subscriptionId = nextId;
            nextId += 2;
            subscribeTime = millis();
            phase = Phase::AwaitSubscribe;
        }
    }
}

static void readRegistration(ConstByteSpan bytes)
{
    for (size_t i = 0; i < bytes.size(); ++i) {
        uint8_t byte = bytes[i];
        if (controlBytes < 4) controlSize |= uint32_t(byte) << (8 * controlBytes);
        else if (controlSize < sizeof(work->control)) work->control[controlBytes - 4] = byte;
        ++controlBytes;
        if (controlBytes == 4 && controlSize >= sizeof(work->control)) {
            phase = Phase::Closed;
            return;
        }
        if (controlBytes < 4 || controlBytes - 4 != controlSize) continue;
        {
            work->control[controlSize] = 0;
            std::unique_ptr<cJSON, decltype(&cJSON_Delete)> msg(cJSON_Parse(work->control), cJSON_Delete);
            const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(msg.get(), "id"));
            const char *type = cJSON_GetStringValue(cJSON_GetObjectItem(msg.get(), "type"));
            if (id && type && !strcmp(id, "nachos-reg") && !strcmp(type, "res")) {
                auto error = cJSON_GetObjectItem(msg.get(), "error");
                phase = (!error || cJSON_IsNull(error) || cJSON_IsFalse(error)) ? Phase::Subscribe : Phase::Closed;
                report(phase == Phase::Subscribe ? "Connecting to Muse" : "Muse setup failed");
            }
        }
        controlBytes = controlSize = 0;
    }
}

static void receive(void *, const uint8_t *msg, uint32_t len)
{
    DecodedServiceResponseEnvelope envelope{};
    DecodedServiceFrame frame{};
    HeaderView headers[32];
    if (!DecodeServiceResponseEnvelopeDetailed({msg, len}, envelope).ok() ||
        !DecodeServerServiceFrameDetailed(envelope.payload, headers, frame).ok()) return;
    bool response = frame.kind == ServiceFrameKind::Response;
    bool end = response ? frame.response.end_body : frame.body_chunk.end_body;
    if (frame.stream_id == 1) {
        if (frame.kind == ServiceFrameKind::Reset || end || (response && frame.response.status >= 400)) {
            phase = Phase::Closed;
            subscriptionId = 0;
            subscribed = false;
        } else if (phase == Phase::AwaitRegister)
            readRegistration(response ? frame.response.body : frame.body_chunk.data);
    } else if (subscriptionId && frame.stream_id == subscriptionId) {
        if (response) {
            subscribed = frame.response.status >= 200 && frame.response.status < 300;
            if (subscribed) lastSubscriptionReply = millis();
            phase = Phase::Ready;
            report(subscribed ? "Muse ready" : "Reply on phone");
        }
        if (subscribed && requestId && (response || frame.kind == ServiceFrameKind::BodyChunk)) {
            auto data = response ? frame.response.body : frame.body_chunk.data;
            work->reply.feed(data.data(), data.size());
            if (end) work->reply.feed(reinterpret_cast<const uint8_t *>("\n"), 1);
            publishReply();
        }
        if (end || frame.kind == ServiceFrameKind::Reset) {
            subscribed = false;
            subscriptionId = 0;
            phase = Phase::Ready;
            if (requestId && *work->reply.user) finish("Check reply in Muse");
            else if (!requestId && !work->answerCount) report("Reply on phone");
        }
    } else if (requestId && frame.stream_id == requestId && !*work->reply.user) {
        if (response) responseStatus = frame.response.status;
        auto data = response ? frame.response.body : frame.body_chunk.data;
        work->reply.addAck(data.data(), data.size());
        if (frame.kind == ServiceFrameKind::Reset) finish("Delivery unknown");
        else if (end) {
            if (responseStatus < 200 || responseStatus >= 300) finish("Muse request failed");
            else if (!work->reply.acknowledge()) finish("Check reply in Muse");
            else if (work->reply.complete) publishReply();
            else if (!subscribed) finish("Check reply in Muse");
            else {
                requestTime = millis();
                report("Waiting for Muse");
            }
        }
    }
}

static const char *ask(const char *text, const char *taskKey = nullptr)
{
    if (!*text) return "Say a Muse request";
    if (taskKey && (!*taskKey || strlen(taskKey) >= sizeof(calendarKey))) return "Invalid task key";
    if (phase != Phase::Ready) return "Open Muse on phone";
    if (requestId || transmitting || (!taskKey && work->answerCount == work->queueCapacity)) return "Muse busy";
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> body(cJSON_CreateObject(), cJSON_Delete);
    if (!body || !cJSON_AddStringToObject(body.get(), "message", text) ||
        !cJSON_AddStringToObject(body.get(), "output_modality", "text") ||
        !cJSON_AddStringToObject(body.get(), "device_id", nodeId)) return "Muse memory low";
    std::unique_ptr<char, decltype(&cJSON_free)> json(cJSON_PrintUnformatted(body.get()), cJSON_free);
    if (!json) return "Muse memory low";
    HeaderView headers[] = {{"Content-Type", "application/json"}};
    ServiceFrameView frame{};
    frame.kind = ServiceFrameKind::Request;
    frame.stream_id = nextId;
    frame.request = {"POST", "/chat/stream", headers,
        {reinterpret_cast<const uint8_t *>(json.get()), strlen(json.get())}, true};
    if (!sendFrame(frame)) return "Muse send unavailable";
    work->reply.begin();
    if (taskKey) strcpy(calendarKey, taskKey); // 32-byte client key from the persisted task.
    requestId = nextId;
    nextId += 2;
    requestTime = millis();
    responseStatus = 0;
    return "Sending to Muse";
}
#include "muse_pending.h"
} // namespace museChat
