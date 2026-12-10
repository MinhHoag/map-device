#pragma once
#include <cJSON.h>
#include <cstring>
#include <memory>

namespace museChat {
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
inline const char *field(cJSON *obj, const char *key)
{
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(obj, key));
    return s ? s : "";
}

// Owned by the session task in PSRAM. Replay early events after the POST gives
// us the user message ID. An incomplete or oversized record cannot become text.
struct ReplyReader {
    char early[16384], line[12288], ack[2048], answer[2048];
    size_t earlyLen, lineLen, ackLen, answerLen;
    char user[128], alternate[128], chat[128], assistant[128];
    double lastAppendSeq;
    bool following, skipLine, overflow, complete;

    void begin() {
        earlyLen = lineLen = ackLen = answerLen = 0;
        user[0] = alternate[0] = chat[0] = assistant[0] = answer[0] = 0;
        following = skipLine = overflow = complete = false;
        lastAppendSeq = 0;
    }
    void addAck(const uint8_t *data, size_t n) {
        if (n >= sizeof(ack) - ackLen) { overflow = true; return; }
        if (n) memcpy(ack + ackLen, data, n);
        ackLen += n;
        ack[ackLen] = 0;
    }
    void addText(const char *text) {
        size_t n = strlen(text);
        if (n >= sizeof(answer) - answerLen) {
            n = sizeof(answer) - answerLen - 1;
            memcpy(answer + answerLen, text, n);
            const char tail[] = "\n[More in Muse]";
            memcpy(answer + sizeof(answer) - sizeof(tail), tail, sizeof(tail));
        } else memcpy(answer + answerLen, text, n + 1);
        answerLen += n;
    }
    void event() {
        Json row(cJSON_Parse(line), cJSON_Delete);
        if (strcmp(field(row.get(), "type"), "event")) return;
        auto p = cJSON_GetObjectItem(row.get(), "payload");
        const char *session = field(p, "session_id");
        if (*chat && *session && strcmp(chat, session)) return;
        const char *kind = field(row.get(), "event");
        if (!*kind) kind = field(row.get(), "event_name");
        const char *id = field(p, "message_id");
        if (!*id) id = field(row.get(), "message_id");
        if (!*id) id = field(p, "id");
        if (!*id || strlen(id) >= sizeof(assistant)) return;
        if (!strcmp(kind, "message.user")) {
            following = !strcmp(id, user) || !strcmp(id, alternate);
            return;
        }
        bool start = !strcmp(kind, "delta.message_start");
        bool append = !strcmp(kind, "delta.text_append");
        bool done = !strcmp(kind, "delta.message_done") || !strcmp(kind, "message.assistant");
        if (!start && !append && !done) return;
        const char *parent = field(p, "reply_to_message_id");
        if (!*parent) parent = field(p, "parent_message_id");
        bool bound = !strcmp(id, assistant);
        if (*parent && strcmp(parent, id)) {
            if (strcmp(parent, user) && strcmp(parent, alternate)) {
                // Later parentless events from this foreign turn are ambiguous.
                following = false;
                if (bound) assistant[0] = 0;
                return;
            }
        } else if (!bound && !following) return;
        if (!bound) {
            strcpy(assistant, id);
            answerLen = 0;
            answer[0] = 0;
        }
        if (append) {
            auto seq = cJSON_GetObjectItem(row.get(), "seq");
            if (cJSON_IsNumber(seq) && seq->valuedouble > 0) {
                if (seq->valuedouble <= lastAppendSeq) return;
                lastAppendSeq = seq->valuedouble;
            }
            addText(field(p, "text"));
        }
        if (!done || cJSON_IsFalse(cJSON_GetObjectItem(p, "display_text_ready"))) return;
        const char *text = field(p, "display_text");
        if (!*text) text = field(p, "content");
        if (!*text) text = field(p, "text");
        if (*text) { answerLen = 0; addText(text); }
        complete = answerLen != 0;
    }
    void feed(const uint8_t *data, size_t n) {
        if (!n || overflow || complete) return;
        if (!*user) {
            if (n > sizeof(early) - earlyLen) { overflow = true; return; }
            memcpy(early + earlyLen, data, n);
            earlyLen += n;
            return;
        }
        for (size_t i = 0; i < n && !complete; ++i) {
            if (data[i] == '\n') {
                if (!skipLine && lineLen) { line[lineLen] = 0; event(); }
                skipLine = false;
                lineLen = 0;
            } else if (lineLen < sizeof(line) - 1) line[lineLen++] = data[i];
            else skipLine = true;
        }
    }
    bool acknowledge() {
        if (overflow) return false;
        Json root(cJSON_Parse(ack), cJSON_Delete);
        auto obj = cJSON_GetObjectItem(root.get(), "result");
        if (!cJSON_IsObject(obj)) obj = root.get();
        const char *id = field(obj, "message_id"), *alt = field(obj, "reply_to_message_id");
        const char *session = field(obj, "session_id");
        if (!*id || strlen(id) >= sizeof(user) || strlen(alt) >= sizeof(alternate) ||
            strlen(session) >= sizeof(chat)) return false;
        strcpy(user, id);
        strcpy(alternate, alt);
        strcpy(chat, session);
        feed(reinterpret_cast<const uint8_t *>(early), earlyLen);
        return true;
    }
};
} // namespace museChat
