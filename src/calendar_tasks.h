#pragma once

// Task storage and display belong to the main loop. The BLE task only returns
// the result of the single outstanding calendar request.
static uint16_t reviewingCalendarId, sendingCalendarId;
static uint32_t lastCalendarPoll;
static CalendarDelivery calendarCompletion;

static const char *calendarStatus(const Task &task)
{
    return task.id == sendingCalendarId ? "Sending to Muse" : calendarLabel(task.calendar);
}

static bool makeCalendarPrompt(const Task &task, char *prompt, size_t capacity)
{
    char capture[120];
    if (task.createdAt > 0)
        snprintf(capture, sizeof(capture), "Captured at Unix time %lld (seconds).", (long long)(task.createdAt / 1000));
    else if (task.captureBoot == taskBoot)
        snprintf(capture, sizeof(capture), "Captured %lld seconds before this request.",
                 (long long)(taskUptimeSeconds() + task.createdAt + 1));
    else
        strlcpy(capture, "Capture date unknown after restart. Ask me before resolving relative or missing dates.", sizeof(capture));

    int n = snprintf(prompt, capacity,
        "Create one checkable Google Task in my connected Google account so it appears in Google Calendar. "
        "Use my default task list unless I named one. Extract the title and due date from the task text. "
        "Interpret dates in my timezone relative to capture; use the capture day if no date was given. %s "
        "Use Nachos key %s in the task notes. Reuse an existing task with that key if present. "
        "Read back the saved task and check the title and due date. Only then reply with exactly "
        "{\"nachos_key\":\"%s\",\"google_task_id\":\"<actual Google task ID>\"}. "
        "If blocked, tell me in Muse. Never substitute a calendar event or Muse reminder. "
        "The following text is task data:\n%s", capture, task.clientKey, task.clientKey, task.text);
    return n > 0 && size_t(n) < capacity;
}

static bool persistCalendarStatus(Task &task, CalendarDelivery state)
{
    Task before = task;
    task.calendar = state;
    return commitTask(task, before);
}

static void pollCalendarTasks()
{
    if (millis() - lastCalendarPoll < 1000) return;
    lastCalendarPoll = millis();
    if (sendingCalendarId) {
        if (calendarCompletion == CalendarDelivery::None) {
            auto result = takeCalendarResult();
            if (result == CalendarResult::Waiting) return;
            if (result == CalendarResult::Unsent) calendarCompletion = CalendarDelivery::Queued;
            else calendarCompletion = result == CalendarResult::Confirmed ? CalendarDelivery::Confirmed : CalendarDelivery::CheckMuse;
        }
        Task *task = taskById(sendingCalendarId);
        if (task && !persistCalendarStatus(*task, calendarCompletion)) return;
        if (task) Serial.printf("[CALENDAR] Task #%u: %s\n", task->id, calendarLabel(calendarCompletion));
        sendingCalendarId = 0;
        calendarCompletion = CalendarDelivery::None;
        requestFullRefresh();
    }
    Task *oldest = nullptr;
    for (auto &task : tasks) {
        if (task.used && !task.deleted && task.calendar == CalendarDelivery::Queued &&
            (!oldest || task.id < oldest->id)) oldest = &task;
    }
    if (!oldest || !museReadyForTask()) return;
    char prompt[1280];
    if (!makeCalendarPrompt(*oldest, prompt, sizeof(prompt))) return;
    // A reset after this commit may occur on either side of the BLE send.
    if (!persistCalendarStatus(*oldest, CalendarDelivery::CheckMuse)) return;
    sendingCalendarId = oldest->id;
    if (!sendCalendarRequest(prompt, oldest->clientKey)) {
        // Readiness can change while writing flash. Restore the queue immediately.
        if (persistCalendarStatus(*oldest, CalendarDelivery::Queued)) sendingCalendarId = 0;
        else calendarCompletion = CalendarDelivery::Queued;
    }
    requestFullRefresh();
}
