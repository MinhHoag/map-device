#pragma once

// Sample positions refer to the same 16 kHz stream for scoring and command capture.
constexpr size_t wakeHop = SAMPLE_RATE * 3 / 4;
constexpr size_t wakeWindow = 2 * wakeHop;
constexpr size_t wakeHistory = SAMPLE_RATE * 12;
int16_t *wakeRing = nullptr;
uint64_t writtenSamples = 0;

void initWakeAudio()
{
    wakeRing = static_cast<int16_t *>(ps_malloc(wakeHistory * sizeof(int16_t)));
}

uint64_t wakeAudioEnd()
{
    portENTER_CRITICAL(&recordingLock);
    uint64_t end = writtenSamples;
    portEXIT_CRITICAL(&recordingLock);
    return end;
}

void rememberWakeAudio(const int16_t *pcm, size_t n)
{
    if (!wakeRing) return;
    const size_t offset = wakeAudioEnd() % wakeHistory;
    const size_t first = std::min(n, wakeHistory - offset);
    memcpy(wakeRing + offset, pcm, first * sizeof(*pcm));
    memcpy(wakeRing, pcm + first, (n - first) * sizeof(*pcm));
    portENTER_CRITICAL(&recordingLock);
    writtenSamples += n;
    portEXIT_CRITICAL(&recordingLock);
}

bool copyWakeAudio(int16_t *out, uint64_t start, size_t n)
{
    const uint64_t end = wakeAudioEnd();
    if (end < start + n || end - start > wakeHistory - 256) return false;
    const size_t offset = start % wakeHistory;
    const size_t first = std::min(n, wakeHistory - offset);
    memcpy(out, wakeRing + offset, first * sizeof(*out));
    memcpy(out + first, wakeRing, (n - first) * sizeof(*out));
    return wakeAudioEnd() - start <= wakeHistory - 256;
}
