#pragma once
#include <ctype.h>
#include <stdint.h>
#include <initializer_list>

void beginMuse();
const char *museStatus();
uint32_t musePairPrompt();
bool musePairPromptVisible(uint32_t id);
void musePairPromptDisplayed(uint32_t id);
void museConfirmPairing(uint32_t id);
const char *sendToMuse(const char *message);

inline const char *afterMusePhrase(const char *text, const char *phrase)
{
    if (!text) return nullptr;
    auto separator = [](char c) {
        return c && (isspace((unsigned char)c) || c == ',' || c == ':' || c == '.' || c == '!' || c == '?');
    };
    while (separator(*text)) ++text;
    for (; *phrase; ++phrase) {
        if (*phrase == ' ') {
            if (!separator(*text)) return nullptr;
            while (separator(*text)) ++text;
        } else if (tolower((unsigned char)*text) == *phrase) ++text;
        else return nullptr;
    }
    if (*text && !separator(*text)) return nullptr;
    while (separator(*text)) ++text;
    return text;
}

// Both REC and hands-free capture can include the wake phrase in the transcript.
inline const char *museVoiceRequest(const char *text)
{
    if (const char *afterWake = afterMusePhrase(text, "hey nachos")) text = afterWake;
    for (const char *phrase : {"send this to muse", "ask muse"}) {
        if (const char *p = afterMusePhrase(text, phrase)) {
            return p;
        }
    }
    return nullptr;
}
