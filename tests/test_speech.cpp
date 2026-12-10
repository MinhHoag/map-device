#include "platform.h"
#include <cmath>
#include "sync_clock.h"
constexpr size_t SAMPLE_RATE = 16000;
int16_t samples[SAMPLE_RATE * 8];
int16_t *recBuffer = samples;
size_t recMaxSamples = SAMPLE_RATE * 8, recCount = 0;
bool micOk = true, recording = false, hasPsram = true, recReserved = false;
int recordingLock;
#define portENTER_CRITICAL(lock) ((void)(lock))
#define portEXIT_CRITICAL(lock) ((void)(lock))
bool psramFound() { return hasPsram; }
struct stt_result_t { char text[1024]; float fe_ms, model_ms, dec_ms; };
#include "transcript_review.h"
TranscriptReview transcript;
void refreshTranscript() {}
int openStatus = 0, opens = 0, starts = 0, takeStatus = -2;
const char *decoded = "add buy milk";
bool engineBusy = false;
int stt_engine_open() { ++opens; return openStatus; }
int stt_engine_busy() { return engineBusy; }
int stt_engine_start(const int16_t *pcm, int n, int channels) {
    assert(pcm == samples && n == (int)recCount && channels == 1);
    ++starts; engineBusy = true; return 0;
}
int stt_engine_take(stt_result_t *out) {
    strcpy(out->text, decoded);
    out->fe_ms = 1; out->model_ms = 2; out->dec_ms = 3;
    int result = takeStatus; takeStatus = -2; return result;
}
int addedTasks = 0;
int16_t *wakePcm = nullptr;
bool wakeScoring = false, wakeSessionActive = false;
unsigned wakeChecks = 0;
float bestWakeScore = 0;
void addTask(const char *text) { assert(!strcmp(text, "buy milk")); ++addedTasks; }
void handleVoice(const char *text) { assert(!strcmp(text, "add buy milk")); addTask("buy milk"); }
#include "speech_test.h"

int main()
{
    struct tm date;
    assert(parseHttpClock("Sat, 05 Dec 2026 01:24:23 GMT", &date));
    assert(date.tm_year == 126 && date.tm_mon == 11 && date.tm_mday == 5);
    assert(!parseHttpClock("Sat, 05 Nope 2026 01:24:23 GMT", &date));
    assert(!parseHttpClock("Sat, 05 Dec 2026 31:24:23 GMT", &date));
    assert(!parseHttpClock("Sat, 05 Dec 2026 01:24:23 GMTjunk", &date));
    uint32_t epoch;
    assert(parseClockEpoch("1796310000", &epoch) && epoch == 1796310000U);
    assert(!parseClockEpoch("", &epoch));
    assert(!parseClockEpoch("0", &epoch));
    assert(!parseClockEpoch("1796310000x", &epoch));
    assert(!parseClockEpoch("99999999999999999999", &epoch));
    micOk = false; startSpeechTest(); assert(!recording && !speechTestRecording);
    micOk = true; hasPsram = false; startSpeechTest(); assert(!recording);
    hasPsram = true;
    clockMs = 10000; startSpeechTest();
    assert(recording && speechTestRecording && recCount == 0);
    clockMs += 4999; pollSpeechTest(); assert(recording && starts == 0);
    recCount = SAMPLE_RATE * 8;
    for (auto &sample : samples) sample = -32768;
    ++clockMs; pollSpeechTest();
    assert(!recording && !speechTestRecording && opens == 1 && starts == 1);
    startSpeechTest(); assert(!recording); // Busy engine must not overwrite audio.
    engineBusy = false; takeStatus = 0; pollSpeechTest(); assert(takeStatus == -2 && !recReserved && addedTasks == 0);
    openStatus = -2; recognizeRecording(); assert(starts == 1 && !recReserved); // Bad model isn't a success.
    assert(transcript.state == ReviewState::Failed);
    openStatus = 0; recCount = 0; recognizeRecording(); assert(starts == 1);
    recCount = SAMPLE_RATE * 8;
    recReserved = true; recognizeRecording(true);
    assert(starts == 2 && recReserved);
    startSpeechTest(); assert(!recording && recReserved);
    engineBusy = false; takeStatus = 0; pollSpeechTest(); assert(!recReserved && addedTasks == 1);
    recognizeRecording(true);
    engineBusy = false; takeStatus = -3; pollSpeechTest(); assert(!recReserved && addedTasks == 1);
    recording = true; recCount = SAMPLE_RATE; recognizeRecording(); assert(starts == 3);
    recording = false; wakeScoring = true; engineBusy = true;
    recognizeRecording(true);
    assert(speechWaitingForWake && recReserved && starts == 3);
    pollSpeechTest(); assert(starts == 3);
    wakeScoring = false; engineBusy = false;
    pollSpeechTest(); assert(!speechWaitingForWake && starts == 4);
    engineBusy = false; takeStatus = 0;
    pollSpeechTest(); assert(addedTasks == 2 && !recReserved);
    assert(transcript.state == ReviewState::Heard && !strcmp(transcript.text, "add buy milk"));
    std::string longText(1023, 'x');
    decoded = longText.c_str();
    recognizeRecording();
    assert(transcript.state == ReviewState::Working);
    engineBusy = false; takeStatus = 0; pollSpeechTest();
    assert(!strcmp(transcript.text, decoded));
    size_t offset = 0, length = 0;
    while (transcript.text[offset]) {
        size_t step = transcriptLine(transcript.text + offset, 14, length);
        assert(step == length && step > 0 && step <= 14);
        offset += step;
    }
    assert(offset == longText.size());
    assert(transcriptLine("pack the blue notebook", 14, length) == 14 && length == 13);
    transcript.showReply(strdup(u8"Here\u2019s the answer.\r\nRead page two."));
    assert(transcript.state == ReviewState::MuseReply && transcript.offset == 0);
    assert(!strcmp(transcript.text, "Here's the answer.\nRead page two."));
    decoded = ""; recognizeRecording();
    engineBusy = false; takeStatus = 0; pollSpeechTest();
    assert(transcript.state == ReviewState::Empty && !transcript.text[0]);
    wakeSessionActive = recReserved = true;
    takeStatus = 0;
    int before = starts;
    recognizeRecording();
    startSpeechTest();
    pollSpeechTest();
    assert(starts == before && !recording && recReserved && takeStatus == 0);
    puts("PASS: hardware guards, five-second capture, busy guard, result, invalid model and empty clip.");
}
