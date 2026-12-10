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
static bool aborted;
static void mgds_send_abort(int *) { aborted = true; }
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
    frameSent(nullptr, true); // BLE accepted the final fragment.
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

static void bodyChunk(int64_t stream, const std::string &bytes, bool end = false)
{
    ServiceFrameView frame{};
    frame.kind = ServiceFrameKind::BodyChunk;
    frame.stream_id = stream;
    frame.body_chunk = {{reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size()}, end};
    inbound(frame);
}

static void expectChat(const char *expected)
{
    auto frame = outbound();
    assert(frame.request.path == "/chat/stream");
    auto body = cJSON_ParseWithLength(reinterpret_cast<const char *>(frame.request.body.data()),
                                      frame.request.body.size());
    assert(body && !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(body, "message")), expected));
    cJSON_Delete(body);
}

static void testPendingRequests()
{
    state(nullptr, mg_session_state_closed, 0);
    assert(!strcmp(submit("", false), "Say a Muse request"));
    assert(!strcmp(submit(std::string(3801, 'x').c_str(), false), "Muse request too long"));
    char first[] = "first question";
    assert(!strcmp(submit(first, false), "Queued for Muse"));
    first[0] = 'X'; // The transcript buffer is reused after capture.
    assert(!strcmp(submit("second question", false), "Queued for Muse"));
    assert(!drainPending());
    phase = Phase::Ready;
    assert(!strcmp(drainPending(), "Sending to Muse"));
    assert(!strcmp(submit("third question", true), "Queued for Muse"));
    frameSent(nullptr, false); // Disconnect before the last fragment.
    state(nullptr, mg_session_state_closed, 0);
    assert(work->pendingCount == 3 && !drainPending());
    phase = Phase::Ready;
    now += 1000;
    assert(!strcmp(drainPending(), "Sending to Muse"));
    expectChat("first question");
    assert(work->pendingCount == 2 && !drainPending()); // Still awaiting the response.
    ServiceFrameView response{};
    response.stream_id = requestId;
    response.kind = ServiceFrameKind::Response;
    response.response.status = 200;
    response.response.end_body = true;
    inbound(response);
    assert(!strcmp(drainPending(), "Sending to Muse"));
    expectChat("second question");
    state(nullptr, mg_session_state_closed, 0); // Sent, acknowledgment unknown: avoid replay.
    assert(!drainPending() && work->pendingCount == 1);
    phase = Phase::Ready;
    assert(!strcmp(drainPending(), "Sending to Muse"));
    expectChat("third question");
    assert(work->pendingCount == 0 && !drainPending());

    state(nullptr, mg_session_state_closed, 0);
    for (size_t i = 0; i < work->queueCapacity; ++i)
        assert(!strcmp(submit("one entry", false), "Queued for Muse"));
    assert(!strcmp(submit("overflow", false), "Muse queue full"));
    clearPending();
    assert(!work->pendingCount && !drainPending());
}

int main()
{
    assert(!strcmp(museVoiceRequest("as ask muse what st the like to day"), "what st the like to day"));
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
    assert(phase == Phase::Subscribe);
    poll();
    auto sub = outbound();
    assert(sub.request.path == "/chat/subscribe" && sub.request.end_body);
    auto subId = sub.stream_id;
    reply = {};
    reply.kind = ServiceFrameKind::Response;
    reply.stream_id = subId;
    reply.response.status = 200;
    inbound(reply);
    assert(phase == Phase::Ready && subscribed);
    assert(prepareForTask());
    // Simulate an idle BLE connection while the phone app stops responding.
    now += 60000;
    assert(!prepareForTask());
    auto reset = outbound();
    assert(reset.kind == ServiceFrameKind::Reset && reset.stream_id == subId);
    poll();
    auto probe = outbound();
    assert(probe.request.path == "/chat/subscribe");
    inbound(reply); // A late response for the retired subscription.
    assert(!prepareForTask());
    now += 10000;
    poll();
    assert(phase == Phase::Ready && !prepareForTask());
    now += 5000;
    assert(!prepareForTask());
    assert(outbound().kind == ServiceFrameKind::Reset);
    poll();
    probe = outbound();
    assert(probe.request.path == "/chat/subscribe");
    subId = probe.stream_id;
    reply.stream_id = subId;
    inbound(reply);
    assert(prepareForTask());
    auto message = "Where is \"East Hall\"?";
    assert(!strcmp(ask(message), "Sending to Muse"));
    assert(!strcmp(ask(message), "Muse busy"));
    auto chat = outbound();
    assert(chat.stream_id != subId && chat.request.path == "/chat/stream" && chat.request.end_body);
    auto body = cJSON_ParseWithLength(reinterpret_cast<const char *>(chat.request.body.data()), chat.request.body.size());
    assert(body && !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(body, "message")), message));
    cJSON_Delete(body);
    reply = {};
    reply.stream_id = chat.stream_id;
    reply.kind = ServiceFrameKind::Response;
    reply.response.status = 200;
    inbound(reply);
    assert(requestId == chat.stream_id && feedback == "Muse ready");
    const char *early = R"({"type":"event","event":"message.user","payload":{"message_id":"u1","session_id":"main"}})";
    bodyChunk(subId, std::string(early) + "\n");
    // Split both the send acknowledgment and the subscription across wire frames.
    bodyChunk(requestId, R"({"result":{"mess)");
    bodyChunk(requestId, R"(age_id":"u1","session_id":"main"}})", true);
    assert(feedback == "Waiting for Muse" && requestId);
    bodyChunk(subId, R"({"type":"event","event":"message.assistant","payload":{"session_id":"other","message_id":"x","display_text":"wrong"}})" "\n");
    bodyChunk(subId, R"({"type":"event","event":"delta.text_append","payload":{"message_id":"r1","parent_message_id":"r1","text":"East "}})" "\n");
    bodyChunk(subId, R"({"type":"event","event":"delta.text_append","payload":{"message_id":"r1","text":"Hall"}})" "\n");
    assert(work->answerCount == 0);
    bodyChunk(subId, R"({"type":"event","event":"delta.message_)");
    bodyChunk(subId, R"(done","payload":{"message_id":"r1"}})" "\n");
    assert(!requestId && work->answerCount && feedback == "Muse replied" && !strcmp(work->reply.answer, "East Hall"));

    assert(!strcmp(ask("task interrupted mid-frame", "expected"), "Sending to Muse"));
    frameSent(nullptr, false);
    assert(!requestId && calendarResult == CalendarResult::Unsent);
    calendarResult = CalendarResult::Waiting;
    assert(!strcmp(ask("task stalled mid-frame", "expected"), "Sending to Muse"));
    now += 60000;
    poll();
    assert(aborted && !requestId && calendarResult == CalendarResult::Unsent);
    calendarResult = CalendarResult::Waiting;

    // A successful POST, an ordinary answer or another task's key cannot confirm a Google write.
    for (const char *key : {"wrong", "expected"}) {
        assert(!strcmp(ask("create the dated Google Task", "expected"), "Sending to Muse"));
        outbound();
        reply.stream_id = requestId;
        reply.response.status = 200;
        inbound(reply);
        bodyChunk(requestId, R"({"message_id":"google-user"})", true);
        assert(requestId && calendarResult == CalendarResult::Waiting);
        std::string event = R"({"type":"event","event":"message.assistant","payload":{"message_id":"assistant","parent_message_id":"google-user","display_text":"{\"nachos_key\":\")";
        event += key;
        event += R"(\",\"google_task_id\":\"remote123\"}"}})";
        bodyChunk(subId, event + "\n");
        assert(!requestId && work->answerCount && !strcmp(work->answers[work->answerHead], "East Hall"));
        assert(calendarResult == (!strcmp(key, "expected") ? CalendarResult::Confirmed : CalendarResult::CheckMuse));
        calendarResult = CalendarResult::Waiting;
    }

    assert(!strcmp(submit(museVoiceRequest("as ask muse what st the like to day"), true), "Sending to Muse"));
    expectChat("what st the like to day");
    bodyChunk(subId, R"({"type":"event","event":"message.assistant","payload":{"message_id":"x","parent_message_id":"other","text":"wrong"}})" "\n");
    bodyChunk(subId, R"({"type":"event","event":"message.assistant","payload":{"message_id":"r","reply_to_message_id":"u2","display_text":"Ready"}})" "\n");
    reply.stream_id = requestId;
    const char postAck[] = R"({"message_id":"u2"})";
    reply.response.body = {reinterpret_cast<const uint8_t *>(postAck), sizeof(postAck)-1};
    reply.response.end_body = true;
    inbound(reply);
    assert(!requestId && work->answerCount && !strcmp(work->reply.answer, "Ready"));
    assert(work->answerCount == 2);
    char *firstAnswer = takeAnswer();
    char *secondAnswer = takeAnswer();
    assert(firstAnswer && !strcmp(firstAnswer, "East Hall"));
    assert(secondAnswer && !strcmp(secondAnswer, "Ready"));
    free(firstAnswer);
    free(secondAnswer);
    assert(!takeAnswer());
    assert(!strcmp(ask(message), "Sending to Muse"));
    outbound();
    reply.stream_id = requestId;
    inbound(reply);
    assert(feedback == "Waiting for Muse");
    bodyChunk(subId, R"({"type":"event","event":"message.assistant","payload":{"message_id":"late","parent_message_id":"u1","display_text":"stale"}})" "\n");
    assert(!work->answerCount && requestId);
    now += 60001;
    poll();
    assert(!requestId && feedback == "Check reply in Muse");
    assert(!strcmp(ask(message), "Sending to Muse"));
    outbound();
    bodyChunk(subId, "", true);
    reply.stream_id = requestId;
    inbound(reply);
    assert(!requestId && !work->answerCount && feedback == "Check reply in Muse");
    assert(!strcmp(ask(message), "Sending to Muse"));
    outbound();
    now += 60001;
    poll();
    assert(!requestId && feedback == "Delivery unknown");
    assert(phase == Phase::Subscribe);
    poll();
    auto renewed = outbound();
    assert(renewed.request.path == "/chat/subscribe" && renewed.stream_id != subId);
    reply = {};
    reply.kind = ServiceFrameKind::Response;
    reply.stream_id = renewed.stream_id;
    reply.response.status = 200;
    inbound(reply);
    assert(!strcmp(ask(message), "Sending to Muse"));
    state(nullptr, mg_session_state_closed, 2);
    auto last = sent;
    poll();
    assert(sent == last && !requestId && feedback == "Delivery unknown");
    auto &reader = work->reply;
    reader.begin();
    reader.addText(std::string(3000, 'a').c_str());
    assert(strlen(reader.answer) == sizeof(reader.answer) - 1 && strstr(reader.answer, "[More in Muse]"));
    testPendingRequests();
    puts("PASS: Muse request queue, reply correlation, display order, timeout and disconnect.");
}
