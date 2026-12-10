#pragma once

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum class ReviewState { Hidden, Working, Heard, Empty, Failed, MuseReply };

// Retain the decoder output independently of command parsing and transient UI hints.
struct TranscriptReview {
    ReviewState state = ReviewState::Hidden;
    char firstClip[sizeof(stt_result_t::text)] = {};
    char *text = firstClip;
    size_t length = 0, capacity = sizeof(firstClip);
    size_t offset = 0;

    TranscriptReview() = default;
    TranscriptReview(const TranscriptReview &) = delete;
    TranscriptReview &operator=(const TranscriptReview &) = delete;
    ~TranscriptReview() { if (text != firstClip) free(text); }

    void begin() {
        if (text != firstClip) free(text);
        text = firstClip;
        capacity = sizeof(firstClip);
        text[0] = 0;
        offset = length = 0;
        state = ReviewState::Working;
    }
    bool append(const char *clip) {
        size_t n = strlen(clip);
        if (!n) return true;
        size_t required = length + (length != 0) + n + 1;
        if (required > capacity) {
            size_t next = capacity * 2;
            if (next < required) next = required;
            bool first = text == firstClip;
            char *grown = static_cast<char *>(realloc(first ? nullptr : text, next));
            if (!grown) return false;
            if (first) memcpy(grown, firstClip, length);
            text = grown;
            capacity = next;
        }
        if (length) text[length++] = ' ';
        memcpy(text + length, clip, n + 1);
        length += n;
        return true;
    }
    void receive(const stt_result_t &result) {
        begin();
        append(result.text);  // A single engine result always fits firstClip.
        state = text[0] ? ReviewState::Heard : ReviewState::Empty;
    }
    void showReply(char *owned) {
        begin();
        text = owned;
        // The built-in e-paper font accepts one byte per glyph.
        char *out = text;
        for (const char *p = text; *p; ) {
            unsigned char c = *p++;
            if (c < 128) {
                if (c != '\r') *out++ = c == '\t' ? ' ' : c;
                continue;
            }
            char glyph = '?';
            if (c == 0xe2 && (unsigned char)p[0] == 0x80) {
                switch ((unsigned char)p[1]) {
                    case 0x98: case 0x99: glyph = '\''; break;
                    case 0x9c: case 0x9d: glyph = '"'; break;
                    case 0x93: case 0x94: glyph = '-'; break;
                }
            }
            *out++ = glyph;
            while (((unsigned char)*p & 0xc0) == 0x80) ++p;
        }
        *out = 0;
        length = out - text;
        capacity = length + 1;
        state = ReviewState::MuseReply;
    }
};

// Advance through the original buffer without inserting page breaks into it.
inline size_t transcriptLine(const char *p, size_t columns, size_t &length)
{
    length = 0;
    while (length < columns && p[length] && p[length] != '\n') ++length;
    if (p[length] == '\n') return length + 1;
    if (!p[length]) return length;
    size_t split = length;
    while (split && p[split] != ' ') --split;
    if (split) { length = split; return split + 1; }
    return length;
}
