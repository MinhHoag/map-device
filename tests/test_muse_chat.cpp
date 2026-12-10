// Host regression for the firmware's real service codec, chat and voice router.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <mgcommands.h>
#include "muse_bridge.h"

static unsigned now;
static unsigned millis() { return now; }
static std::string feedback;
static void report(const char *s) { feedback = s; }
static char nodeId[] = "homelink-aabbcc";
static int session;
static constexpr int MGDS_OK = 0;
static std::vector<uint8_t> sent;
static int mgds_send(int *, const uint8_t *p, size_t n) { sent.assign(p, p + n); return MGDS_OK; }
#include "muse_chat.h"
using namespace museChat;

static DecodedServiceFrame outbound()
{
    DecodedServiceRequestEnvelope packet{};
    DecodedServiceFrame frame{};
    static HeaderView headers[5];
    assert(DecodeServiceRequestEnvelopeDetailed({sent.data(), sent.size()}, packet).ok());
    assert(packet.service == ServiceType::Daemon);
    assert(DecodeServiceFrameDetailed(packet.payload, headers, frame).ok());
    transmitting = false; // BLE accepted the final fragment.
    return frame;
}

static void inbound(const ServiceFrameView &frame)
{
    uint8_t scratch[1024], packet[1100];
    auto f = EncodeServiceFrame(frame, scratch);
    assert(f.ok());
    auto p = EncodeServiceResponseEnvelope({scratch, f.size()}, packet);
    assert(p.ok());
    receive(nullptr, packet, p.size());
}

int main()
{
    assert(!museVoiceRequest("Add milk to my list"));
    assert(!museVoiceRequest("ask museum hours"));
    assert(!strcmp(museVoiceRequest("I meant to ask Muse"), ""));
    assert(!strcmp(museVoiceRequest("as ASK MUS, Keep My Case!"), "Keep My Case!"));
    assert(!museVoiceRequest("multitask muse please"));
    assert(!museVoiceRequest("task mw what color is the sky"));
    assert(!strcmp(museVoiceRequest("Send this to Muse, Keep My Case!"), "Keep My Case!"));
    assert(!strcmp(museVoiceRequest("ask Muse"), ""));
    assert(!strcmp(museVoiceRequest("Hey Nachos, ask Muse: What time is it?"), "What time is it?"));
    static Workspace buffers{};
    work = &buffers;
    assert(!strcmp(ask("hello"), "Open Muse on phone") && sent.empty());
    state(nullptr, mg_session_state_open, 1);
    poll();
    auto open = outbound();
    assert(open.stream_id == 1 && open.request.path == "/link-control");
    poll();
    auto reg = outbound();
    assert(reg.kind == ServiceFrameKind::BodyChunk);
    uint32_t n = 0;
    memcpy(&n, reg.body_chunk.data.data(), 4);
    assert(n + 4 == reg.body_chunk.data.size());
    assert(!strcmp(ask("too early"), "Open Muse on phone"));
    const char ack[] = R"({"type":"res","id":"nachos-reg","result":{"status":"registered"}})";
    uint8_t record[4 + sizeof(ack) - 1];
    uint32_t length = sizeof(ack) - 1;
    memcpy(record, &length, 4);
    memcpy(record + 4, ack, length);
    ServiceFrameView reply{};
    reply.stream_id = 1;
    reply.kind = ServiceFrameKind::BodyChunk;
    for (auto &b : record) {
        reply.body_chunk.data = {&b, 1};
        inbound(reply);
    }
    assert(phase == Phase::Ready);
    auto message = "Where is \"East Hall\"?";
    assert(!strcmp(ask(message), "Sending to Muse"));
    assert(!strcmp(ask(message), "Muse busy"));
    auto chat = outbound();
    assert(chat.stream_id == 3 && chat.request.path == "/chat/stream" && chat.request.end_body);
    auto body = cJSON_ParseWithLength(reinterpret_cast<const char *>(chat.request.body.data()), chat.request.body.size());
    assert(body && !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(body, "message")), message));
    cJSON_Delete(body);
    reply = {};
    reply.stream_id = chat.stream_id;
    reply.kind = ServiceFrameKind::Response;
    reply.response.status = 200;
    inbound(reply);
    assert(requestId == 3 && feedback == "Muse ready");
    reply.kind = ServiceFrameKind::BodyChunk;
    reply.body_chunk.end_body = true;
    inbound(reply);
    assert(!requestId && feedback == "Muse accepted");
    const char *heard = museVoiceRequest("as ask muse what st the like to day");
    assert(heard);
    assert(!strcmp(ask(heard), "Sending to Muse"));
    auto second = outbound();
    auto secondBody = cJSON_ParseWithLength(reinterpret_cast<const char *>(second.request.body.data()), second.request.body.size());
    assert(secondBody && !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(secondBody, "message")), "what st the like to day"));
    cJSON_Delete(secondBody);
    now += 60001;
    poll();
    assert(!requestId && feedback == "Delivery unknown");
    assert(!strcmp(ask(message), "Sending to Muse"));
    state(nullptr, mg_session_state_closed, 2);
    auto last = sent;
    poll();
    assert(sent == last && !requestId && feedback == "Delivery unknown");
    puts("Muse routing, registration, request encoding, acknowledgment, timeout and disconnect passed.");
}
