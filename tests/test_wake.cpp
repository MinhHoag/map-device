#include "platform.h"
#include "../lib/BabyTalk/src/stt_engine.h"
#include "transcript_review.h"

constexpr size_t SAMPLE_RATE = 16000;
int16_t samples[SAMPLE_RATE * 8], history[SAMPLE_RATE * 12], detector[24000];
int16_t *recBuffer = samples;
size_t recMaxSamples = SAMPLE_RATE * 8, recCount = 0;
bool micOk = true, recording = false, recReserved = false, wakeCapturing = false;
#define portENTER_CRITICAL(lock) ((void)0)
#define portEXIT_CRITICAL(lock) ((void)0)
void *ps_malloc(size_t n) { return malloc(n); }
#include "wake_audio.h"
TranscriptReview transcript;
enum class Screen { Home, Tasks };
Screen screenBeforeListening = Screen::Home;
void wake() {}
void setScreen(Screen) {}
void setMood(Mood) {}
void showMicScreen() {}
void refreshTranscript() {}
void releaseSpeechBuffer() { recReserved = false; }
struct Task { int id; char text[8]; };
int nextTaskId = 1, taskCursor = 0;
int taskCount() { return 0; }
Task *taskById(int) { return nullptr; }
Task *taskAt(int) { return nullptr; }
std::vector<std::string> routes;
void handleVoice(const char *text) { routes.emplace_back(text); }
int constrain(int n, int lo, int hi) { return std::max(lo, std::min(n, hi)); }

std::vector<int16_t> submitted, input;
std::string decoded(180, 'a');
bool busy = false, wakeResult = false;
int takeStatus = 0, segments = 0;
int stt_engine_open() { return 0; }
int stt_engine_set_phrase(const char *const *, int) { return 1; }
int stt_engine_busy() { return busy; }
int stt_engine_start(const int16_t *pcm, int n, int channels) {
    assert(!busy && pcm == recBuffer && n > 0 && size_t(n) <= recMaxSamples && channels == 1);
    submitted.insert(submitted.end(), pcm, pcm + n);
    ++segments;
    busy = true;
    return 0;
}
int stt_engine_take(stt_result_t *out) {
    assert(!busy);
    if (wakeResult) {
        wakeResult = false;
        out->score = 0;
        out->kw_start = 2;
        out->kw_end = 18;
    } else strcpy(out->text, decoded.c_str());
    return takeStatus;
}
#define MAP_NO_DISPLAY
#include "wake_word.h"

void beginSession(int roomAmplitude = 0) {
    assert(!busy && !recReserved && !wakeSessionActive);
    for (size_t i = 0; i < wakeHistory; ++i) history[i] = i % 2 ? roomAmplitude : -roomAmplitude;
    wakeRing = history;
    wakePcm = detector;
    writtenSamples = wakeWindowEnd = 3 * SAMPLE_RATE;
    segments = 0;
    submitted.clear();
    input.clear();
    wakeResult = wakeScoring = true;
    pollWakeWord();
    assert(wakeCapturing && recReserved);
    input.assign(history + commandStart, history + writtenSamples); // Pre-roll at the wake boundary.
}

void feed(unsigned frames, bool voiced, int roomAmplitude = 0) {
    int16_t pcm[wakeFrame];
    for (unsigned i = 0; i < frames; ++i) {
        int amplitude = voiced ? 400 + int(input.size() / wakeFrame % 133) : roomAmplitude;
        for (size_t j = 0; j < wakeFrame; ++j) pcm[j] = 90 + (j % 2 ? amplitude : -amplitude);
        input.insert(input.end(), pcm, pcm + wakeFrame);
        rememberWakeAudio(pcm, wakeFrame);
        // A fake asynchronous decoder takes up to 0.6 seconds per clip.
        if (i % 30 == 29) busy = false;
        if (wakeSessionActive) pollWakeWord();
    }
}

int main() {
    beginSession();
    feed(550, true);
    feed(75, false);  // 1.5 seconds to think, then keep speaking.
    assert(wakeCapturing && segments && routes.empty());
    feed(3000, true);
    feed(99, false);
    assert(wakeCapturing && routes.empty());
    feed(1, false);
    busy = false;
    pollWakeWord();
    assert(!wakeSessionActive && !recReserved && segments > 8);
    // Every sample through the last voiced frame is submitted in order. An
    // entirely quiet final clip may be skipped once the endpoint is known.
    assert(submitted.size() >= input.size() - wakeEndPause && submitted.size() <= input.size());
    assert(std::equal(submitted.begin(), submitted.end(), input.begin()));
    std::string expected = decoded;
    for (int i = 1; i < segments; ++i) expected += " " + decoded;
    assert(routes.size() == 1 && expected.size() > 1024 && routes[0] == expected);
    assert(transcript.state == ReviewState::Heard && expected == transcript.text);

    beginSession();
    feed(210, false);
    assert(!wakeSessionActive && segments == 0 && routes.size() == 1);
    assert(transcript.state == ReviewState::Empty);

    beginSession();
    feed(410, true);
    assert(segments == 1 && busy);
    takeStatus = -3; busy = false; pollWakeWord(); takeStatus = 0;
    assert(transcript.state == ReviewState::Failed && !recReserved && routes.size() == 1);

    beginSession();
    writtenSamples += wakeHistory; // Simulate a stalled main loop.
    pollWakeWord();
    assert(transcript.state == ReviewState::Failed && !recReserved && routes.size() == 1);
    recMaxSamples = SAMPLE_RATE * 3;
    beginSession(120);
    assert(wakeSpeechPower == 240 * 240);
    feed(140, false, 120); // A late first word, above a steady room hum.
    feed(181, true);
    feed(135, false, 120);
    assert(!wakeSessionActive && routes.size() == 2 && segments >= 2);
    puts("PASS: extended wake capture, pause/resume, continuous PCM, combined transcript and recovery.");
}
