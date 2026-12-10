#pragma once
// Included by the BLE bridge. All calls are serialized with the session.
#include <xplat/noise/core/ServiceCodec.h>
#include <cJSON.h>
#include <memory>

namespace museChat {
using namespace musegadgets::noise::core;
enum class Phase { Closed, OpenControl, Register, AwaitRegister, Ready };
struct Workspace {
    uint8_t frame[4096], envelope[4096];
    char control[4096];
    static constexpr size_t queueCapacity = 8;
    char pending[queueCapacity][3801];
    uint8_t pendingHead, pendingCount;
    bool sendingPending, retryPending;
    uint32_t lastAttempt;
};
static Workspace *work;
static Phase phase = Phase::Closed;
static bool transmitting;
static uint32_t controlBytes, controlSize;
static int64_t nextId = 3, requestId;
static uint32_t requestTime;
static int responseStatus;
static void queuedFrameSent(bool whole);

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

static void frameSent(void *, bool whole)
{
    transmitting = false;
    queuedFrameSent(whole);
}

static void state(void *, uint8_t value, uint16_t)
{
    if (requestId) report("Delivery unknown");
    else if (phase == Phase::Ready && value != mg_session_state_open) report("Muse disconnected");
    requestId = 0;
    controlBytes = controlSize = 0;
    transmitting = false;
    phase = value == mg_session_state_open ? Phase::OpenControl : Phase::Closed;
}

static void poll()
{
    if (requestId && millis() - requestTime >= 60000) {
        if (transmitting && work->sendingPending) {
            mgds_send_abort(&session);
            frameSent(nullptr, false);
        } else {
            requestId = 0;
            report("Delivery unknown");
        }
    }
    if (transmitting) return;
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
                phase = (!error || cJSON_IsNull(error) || cJSON_IsFalse(error)) ? Phase::Ready : Phase::Closed;
                report(phase == Phase::Ready ? "Muse ready" : "Muse setup failed");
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
        if (frame.kind == ServiceFrameKind::Reset || end || (response && frame.response.status >= 400))
            phase = Phase::Closed;
        else if (phase == Phase::AwaitRegister)
            readRegistration(response ? frame.response.body : frame.body_chunk.data);
    } else if (requestId && frame.stream_id == requestId) {
        if (response) responseStatus = frame.response.status;
        if (frame.kind == ServiceFrameKind::Reset || end) {
            report(frame.kind == ServiceFrameKind::Reset ? "Delivery unknown" :
                   responseStatus >= 200 && responseStatus < 300 ? "Muse accepted" : "Muse request failed");
            requestId = 0;
        }
    }
}

static const char *ask(const char *text)
{
    if (!*text) return "Say a Muse request";
    if (phase != Phase::Ready) return "Open Muse on phone";
    if (requestId || transmitting) return "Muse busy";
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
    requestId = nextId;
    nextId += 2;
    requestTime = millis();
    responseStatus = 0;
    return "Sending to Muse";
}
#include "muse_pending.h"
} // namespace museChat
