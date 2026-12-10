#pragma once
#include <ctype.h>
#include <stdint.h>
#include <initializer_list>

void beginMuse();
const char *museStatus();
char *takeMuseReply(); // Caller owns the returned text.
uint32_t musePairPrompt();
bool musePairPromptVisible(uint32_t id);
void musePairPromptDisplayed(uint32_t id);
void museConfirmPairing(uint32_t id);
const char *sendToMuse(const char *message);

enum class CalendarResult { Waiting, Unsent, CheckMuse, Confirmed };
bool museReadyForTask();
bool sendCalendarRequest(const char *message, const char *key);
CalendarResult takeCalendarResult();

inline bool museSeparator(char c)
{
    return isspace((unsigned char)c) || c == ',' || c == ':' || c == '.' || c == '!' || c == '?';
}

inline const char *afterMusePhrase(const char *text, const char *phrase)
{
    if (!text) return nullptr;
    while (museSeparator(*text)) ++text;
    for (; *phrase; ++phrase) {
        if (*phrase == ' ') {
            if (!museSeparator(*text)) return nullptr;
            while (museSeparator(*text)) ++text;
        } else if (tolower((unsigned char)*text) == *phrase) ++text;
        else return nullptr;
    }
    if (*text && !museSeparator(*text)) return nullptr;
    while (museSeparator(*text)) ++text;
    return text;
}

// Both REC and hands-free capture can include the wake phrase in the transcript.
inline const char *museVoiceRequest(const char *text)
{
    if (!text) return nullptr;
    if (const char *afterWake = afterMusePhrase(text, "hey nachos")) text = afterWake;
    if (const char *request = afterMusePhrase(text, "send this to muse"))
        return request;
    while (*text) {
        while (museSeparator(*text)) ++text;
        for (const char *phrase : {"ask mus", "ask muse"}) {
            if (const char *request = afterMusePhrase(text, phrase))
                return request;
        }
        while (*text && !museSeparator(*text)) ++text;
    }
    return nullptr;
}
