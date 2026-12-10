#pragma once
// Included inside museChat. The BLE session mutex protects the queue and send state.
static const char *drainPending()
{
    if (!work->pendingCount || phase != Phase::Ready || transmitting || requestId)
        return nullptr;
    if (work->retryPending && millis() - work->lastAttempt < 1000) return nullptr;

    work->retryPending = false;
    ask(work->pending[work->pendingHead]);
    if (requestId) {
        work->sendingPending = true;
        return "Sending to Muse";
    }
    work->lastAttempt = millis();
    work->retryPending = true;
    return nullptr;
}

static const char *submit(const char *text, bool linkAvailable)
{
    if (!text || !*text) return "Say a Muse request";
    if (work->pendingCount == work->queueCapacity) return "Muse queue full";

    // Leave room in the 4096-byte frame for the JSON fields and service headers.
    size_t escapedBytes = 0;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(text); *p; ++p) {
        escapedBytes += *p < 32 ? 6 : (*p == '"' || *p == '\\') ? 2 : 1;
        if (escapedBytes > 3800) return "Muse request too long";
    }
    size_t tail = (work->pendingHead + work->pendingCount) % work->queueCapacity;
    strcpy(work->pending[tail], text);
    ++work->pendingCount;
    if (linkAvailable && work->pendingCount == 1) {
        if (const char *status = drainPending()) return status;
    }
    return "Queued for Muse";
}

static void queuedFrameSent(bool whole)
{
    if (!work->sendingPending) return;
    work->sendingPending = false;
    if (whole) {
        work->pending[work->pendingHead][0] = 0;
        work->pendingHead = (work->pendingHead + 1) % work->queueCapacity;
        --work->pendingCount;
    } else {
        // The peer cannot process an incomplete frame. Retry this entry first.
        requestId = 0;
        work->retryPending = true;
        work->lastAttempt = millis();
        report("Queued for Muse");
    }
}

static void clearPending()
{
    memset(work->pending, 0, sizeof(work->pending));
    work->answerHead = work->answerCount = 0;
    work->pendingHead = work->pendingCount = 0;
    work->sendingPending = work->retryPending = false;
}
