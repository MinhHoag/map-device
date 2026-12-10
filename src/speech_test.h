#pragma once
#include <esp_heap_caps.h>
#include <esp_partition.h>

bool speechTestRecording = false;
bool speechCreatesTask = false;
bool speechWaitingForWake = false;
uint32_t speechTestStartedMs = 0;

void printSpeechStatus()
{
    Serial.printf("[WAKE] enabled=%u checks=%u best=%.2f\n", wakePcm != nullptr, wakeChecks,
                  wakeChecks ? bestWakeScore : 0.0f);
    const esp_partition_t *model = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "model");
    Serial.printf("[TEST] mic=%s PSRAM=%s recording_buffer=%u seconds\n",
                  micOk ? "ready" : "FAILED", psramFound() ? "ready" : "MISSING",
                  (unsigned)(recMaxSamples / SAMPLE_RATE));
    if (model) Serial.printf("[TEST] model partition at 0x%lx, %lu bytes (contents checked when recognition starts)\n",
                             (unsigned long)model->address, (unsigned long)model->size);
    else Serial.println("[TEST] ERROR: model partition missing; wrong flash layout.");
    Serial.printf("[TEST] free internal RAM=%u, largest block=%u, free PSRAM=%u bytes\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

void releaseSpeechBuffer()
{
    portENTER_CRITICAL(&recordingLock);
    recReserved = false;
    portEXIT_CRITICAL(&recordingLock);
}

void failTranscription()
{
    releaseSpeechBuffer();
    speechCreatesTask = false;
    transcript.state = ReviewState::Failed;
    refreshTranscript();
}

void recognizeRecording(bool createTask = false)
{
    if (wakeSessionActive || speechWaitingForWake) return;
    portENTER_CRITICAL(&recordingLock);
    bool capturing = recording;
    size_t count = recCount;
    if (!capturing && count >= SAMPLE_RATE / 4) recReserved = true;
    portEXIT_CRITICAL(&recordingLock);
    if (capturing || count < SAMPLE_RATE / 4) {
        Serial.println("[STT] ERROR: stop a recording of at least 250 ms first.");
        if (!capturing) releaseSpeechBuffer();
        return;
    }
    if (!psramFound()) { failTranscription(); Serial.println("[STT] ERROR: PSRAM missing."); return; }
    transcript.begin();
#ifdef MAP_MUSE
    showingMuseRequest = false;
#endif
    refreshTranscript();
    if (wakeScoring) {
        speechWaitingForWake = true;
        speechCreatesTask = createTask;
        return;
    }
    if (stt_engine_busy()) { Serial.println("[STT] Busy; wait for the result."); return; }
    Serial.printf("[STT] Loading model for %u samples (%u ms)...\n",
                  (unsigned)count, (unsigned)(count * 1000 / SAMPLE_RATE));
    speechCreatesTask = createTask;
    int status = stt_engine_open();
    if (status) {
        Serial.printf("[STT] ERROR opening model (%d): %s\n", status,
                      status == -1 ? "model partition missing or cannot map" :
                      status == -2 ? "model missing or invalid .mmrt image" : "not enough memory");
        printSpeechStatus();
        failTranscription();
        return;
    }
    status = stt_engine_start(recBuffer, count, 1);
    if (status) { failTranscription(); Serial.printf("[STT] ERROR starting recognition: %d (busy or allocation failure).\n", status); }
    else { setToast("Transcribing..."); Serial.println("[STT] Model accepted. Recognizing locally; please wait..."); }
}

void startSpeechTest()
{
    printSpeechStatus();
    if (!micOk || !recBuffer || !psramFound()) {
        Serial.println("[TEST] Cannot start: microphone and PSRAM must both be ready.");
        return;
    }
    if (speechTestRecording || recReserved || (stt_engine_busy() && !wakeScoring)) { Serial.println("[TEST] Already busy."); return; }
    portENTER_CRITICAL(&recordingLock);
    bool capturing = recording;
    if (!capturing && !recReserved) { recCount = 0; recording = true; recReserved = true; }
    portEXIT_CRITICAL(&recordingLock);
    if (capturing) { Serial.println("[TEST] Stop the current recording first."); return; }
    speechTestRecording = true;
    speechTestStartedMs = millis();
    Serial.println("[TEST] Speak now for 5 seconds, for example: add buy milk.");
}

void pollSpeechTest()
{
    if (speechWaitingForWake && !wakeScoring) {
        speechWaitingForWake = false;
        recognizeRecording(speechCreatesTask);
    }
    if (speechTestRecording && millis() - speechTestStartedMs >= 5000) {
        portENTER_CRITICAL(&recordingLock);
        recording = false;
        size_t count = recCount;
        portEXIT_CRITICAL(&recordingLock);
        speechTestRecording = false;
        uint64_t energy = 0;
        uint32_t peak = 0;
        for (size_t i = 0; i < count; ++i) {
            int32_t value = recBuffer[i];
            uint32_t magnitude = value < 0 ? -value : value;
            if (magnitude > peak) peak = magnitude;
            energy += (int64_t)value * value;
        }
        float rms = count ? sqrtf((float)energy / count) : 0;
        Serial.printf("[TEST] Captured %u samples, %u ms; peak=%u RMS=%.1f\n",
                      (unsigned)count, (unsigned)(count * 1000 / SAMPLE_RATE), (unsigned)peak, rms);
        if (!peak) Serial.println("[TEST] WARNING: all samples are zero; check the Sense microphone connection.");
        recognizeRecording();
    }
    static stt_result_t result;
    if (!wakeSessionActive && !wakeScoring && !stt_engine_busy()) {
        int status = stt_engine_take(&result);
        if (!status) {
            transcript.receive(result);
            refreshTranscript();
            releaseSpeechBuffer();
            setToast(result.text[0] ? result.text : "No speech recognized");
            Serial.printf("[STT] Heard: \"%s\"\n", result.text);
            Serial.printf("[STT] Timing: features=%.0f ms, model=%.0f ms, decode=%.0f ms\n",
                          result.fe_ms, result.model_ms, result.dec_ms);
            if (speechCreatesTask) handleVoice(result.text);
            else Serial.println("[TEST] Done. No task was sent to the backend.");
            speechCreatesTask = false;
        } else if (status != -2) {
            failTranscription();
            setToast("Transcription failed");
            Serial.printf("[STT] ERROR recognizing (%d): %s\n", status,
                          status == -3 ? "not enough memory" : status == -4 ? "invalid clip length" : "engine failure");
            printSpeechStatus();
        }
    }
}
