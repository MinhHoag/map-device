#pragma once

constexpr float wakeCutoff = -17.25f;
int16_t *wakePcm = nullptr;
uint64_t wakeWindowEnd = 0, commandStart = 0, segmentStart = 0, lastSpeechEnd = 0;
size_t segmentLength = 0;
bool wakeScoring = false, wakeSessionActive = false, segmentRunning = false;
unsigned wakeChecks = 0;
float bestWakeScore = -1e30f;
void releaseSpeechBuffer();

void handleWakeVoice(const char *text)
{
    const uint16_t newId = nextTaskId;
    handleVoice(text);
    Task *saved = taskById(newId);
    if (!saved) return;
    for (int i = 0; i < taskCount(); ++i)
        if (taskAt(i) == saved) { taskCursor = i; break; }
    wake();
    setScreen(Screen::Tasks);
    Serial.printf("[WAKE] Saved task #%u: %s\n", saved->id, saved->text);
}

void beginWakeWord()
{
    const char *phrase[] = {"hey nachos"};
    if (micOk && wakeRing && stt_engine_open() == 0 && stt_engine_set_phrase(phrase, 1) > 0)
        wakePcm = static_cast<int16_t *>(ps_malloc(wakeWindow * sizeof(int16_t)));
    Serial.println(wakePcm ? "[WAKE] Ready for Hey Nachos" : "[WAKE] Detector unavailable");
}

constexpr size_t wakeFrame = SAMPLE_RATE / 50; // 20 ms
constexpr size_t wakeEndPause = SAMPLE_RATE * 2;
constexpr size_t wakeStartGrace = SAMPLE_RATE * 4;
uint32_t wakeSpeechPower = 32 * 32;

// Mean square after removing the microphone's DC offset.
uint32_t wakeFramePower(const int16_t *frame)
{
    int64_t sum = 0, squares = 0;
    for (size_t i = 0; i < wakeFrame; ++i) {
        int sample = frame[i];
        sum += sample;
        squares += sample * sample;
    }
    return (squares * int64_t(wakeFrame) - sum * sum) / (wakeFrame * wakeFrame);
}

// Estimate the room level before the wake phrase. A low percentile discounts
// voices and brief transients in that history.
uint32_t wakeThresholdBefore(uint64_t phraseStart)
{
    uint32_t power[50];
    int16_t pcm[wakeFrame];
    if (phraseStart < SAMPLE_RATE) return 32 * 32;
    for (size_t i = 0; i < 50; ++i) {
        if (!copyWakeAudio(pcm, phraseStart - SAMPLE_RATE + i * wakeFrame, wakeFrame)) return 32 * 32;
        power[i] = wakeFramePower(pcm);
    }
    std::sort(power, power + 50);
    // Twice the ambient RMS, with a floor for very quiet rooms.
    return std::max<uint32_t>(32 * 32, std::min<uint32_t>(power[12], 16384U * 16384U) * 4);
}

void finishWakeCommand(bool success)
{
    wakeWindowEnd = wakeAudioEnd() / wakeHop * wakeHop;
    wakeSessionActive = false;
    wakeCapturing = false;
    setScreen(screenBeforeListening);
    setMood(Mood::Idle);
    releaseSpeechBuffer();
    transcript.state = success ? (transcript.length ? ReviewState::Heard : ReviewState::Empty) : ReviewState::Failed;
    refreshTranscript();
    if (success) {
        Serial.printf("[STT] Heard: \"%s\"\n", transcript.text);
        if (transcript.length) handleWakeVoice(transcript.text);
    }
}

void captureWakeCommand()
{
    if (segmentRunning) {
        if (stt_engine_busy()) return; // The mic continues writing into wakeRing.
        static stt_result_t result;
        segmentRunning = false;
        if (stt_engine_take(&result) || !transcript.append(result.text)) {
            Serial.println("[WAKE] Segment transcription failed");
            finishWakeCommand(false);
            return;
        }
        if (result.text[0]) Serial.printf("[STT] Segment: \"%s\"\n", result.text);
    }
    if (!wakeCapturing) { finishWakeCommand(true); return; }

    size_t count = std::min<uint64_t>(recMaxSamples, wakeAudioEnd() - segmentStart);
    count -= count % wakeFrame;
    if (count <= segmentLength) return;
    if (!copyWakeAudio(recBuffer + segmentLength, segmentStart + segmentLength, count - segmentLength)) {
        Serial.println("[WAKE] Command fell outside microphone history");
        finishWakeCommand(false);
        return;
    }
    while (segmentLength < count) {
        bool voiced = wakeFramePower(recBuffer + segmentLength) > wakeSpeechPower;
        segmentLength += wakeFrame;
        uint64_t end = segmentStart + segmentLength;
        if (voiced) lastSpeechEnd = end;
        uint64_t quiet = end - lastSpeechEnd;
        if (end - commandStart >= wakeStartGrace && quiet >= wakeEndPause) {
            wakeCapturing = false;
            setScreen(screenBeforeListening);
            setMood(Mood::Idle);
            refreshTranscript();
            Serial.printf("[WAKE] Command captured: %llu ms\n", (end - commandStart) * 1000ULL / SAMPLE_RATE);
        }
        // Prefer a 120 ms word gap in the second half of the buffer. At
        // capacity submit a full segment, then continue from the next sample.
        bool wordGap = segmentLength >= recMaxSamples / 2 && quiet >= 6 * wakeFrame;
        if (wakeCapturing && segmentLength < recMaxSamples && !wordGap) continue;
        if (lastSpeechEnd > segmentStart) {
            segmentRunning = stt_engine_start(recBuffer, segmentLength, 1) == 0;
            if (!segmentRunning) {
                Serial.println("[WAKE] Could not start segment transcription");
                finishWakeCommand(false);
                return;
            }
        }
        segmentStart = end;
        segmentLength = 0;
        if (!wakeCapturing && !segmentRunning) finishWakeCommand(true);
        return;
    }
}

void pollWakeWord()
{
    if (!wakePcm) return;
    if (wakeSessionActive) { captureWakeCommand(); return; }
    const uint64_t end = wakeAudioEnd();
    if (wakeScoring) {
        if (stt_engine_busy()) return;
        static stt_result_t result;
        int rc = stt_engine_take(&result);
        wakeScoring = false;
        ++wakeChecks;
        if (!rc) bestWakeScore = std::max(bestWakeScore, result.score);
        if (!rc && result.score >= wakeCutoff) {
            portENTER_CRITICAL(&recordingLock);
            bool accept = !recording && !recReserved;
            if (accept) { recReserved = true; recCount = 0; }
            portEXIT_CRITICAL(&recordingLock);
            if (accept) {
                // kw_end is an 80 ms CTC frame. Include a small lead-in for the first command word.
                int skip = constrain(result.kw_end * 1280 - 640, 0, int(wakeWindow));
                commandStart = wakeWindowEnd - wakeWindow + skip;
                int onset = constrain(result.kw_start * 1280, 0, int(wakeWindow));
                wakeSpeechPower = wakeThresholdBefore(wakeWindowEnd - wakeWindow + onset);
                segmentStart = lastSpeechEnd = commandStart;
                segmentLength = 0;
                wakeSessionActive = wakeCapturing = true;
                wake();
                showMicScreen();
                transcript.begin();
#ifdef MAP_MUSE
                showingMuseRequest = false;
#endif
                Serial.printf("[WAKE] Hey Nachos score=%.2f\n", result.score);
#ifndef MAP_NO_DISPLAY
                render();  // The microphone task keeps writing to its ring during the panel refresh.
                Serial.println("[WAKE] Listening screen rendered");
#endif
                return;
            }
        }
    }
    if (recording || recReserved || stt_engine_busy()) {
        wakeWindowEnd = end / wakeHop * wakeHop;
        return;
    }
    if (end < wakeWindow || end < wakeWindowEnd + wakeHop) return;
    // Catch up after a panel refresh, discarding stale checks after longer interruptions.
    uint64_t next = std::max<uint64_t>(wakeWindow, wakeWindowEnd + wakeHop);
    if (end - next > 3 * wakeHop) next = end / wakeHop * wakeHop;
    wakeWindowEnd = next;
    if (copyWakeAudio(wakePcm, next - wakeWindow, wakeWindow))
        wakeScoring = stt_engine_start(wakePcm, wakeWindow, 1) == 0;
}
