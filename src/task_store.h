#pragma once

// Keep this layout for reading task blobs written by earlier firmware.
struct StoredTaskV1 {
    bool used = false;
    uint16_t id = 0;
    bool checked = false;
    char text[160] = {};
    char serverId[32] = {};
    char clientKey[33] = {};
    bool changed = false;
    bool deleted = false;
    uint32_t revision = 0;
    int64_t createdAt = 0;
};
enum class CalendarDelivery : uint8_t { None, Queued, CheckMuse, Confirmed };
struct Task : StoredTaskV1 {
    CalendarDelivery calendar = CalendarDelivery::None;
    uint32_t captureBoot = 0;
};
static_assert(sizeof(Task) > sizeof(StoredTaskV1), "Task storage versions must have distinct sizes");
const char *calendarLabel(CalendarDelivery state)
{
    switch (state) {
    case CalendarDelivery::Queued: return "Queued for Muse";
    case CalendarDelivery::CheckMuse: return "Check Muse";
    case CalendarDelivery::Confirmed: return "Muse confirmed";
    default: return "";
    }
}
constexpr int MAX_TASKS = 64;
Task tasks[MAX_TASKS];
uint16_t nextTaskId = 1;
int taskCursor = 0;
int pendingRequests = 0;

int taskCount()
{
    int n = 0;
    for (auto &t : tasks) if (t.used && !t.deleted) n++;
    return n;
}

Task *taskAt(int index)   // index among used tasks
{
    for (auto &t : tasks) {
        if (t.used && !t.deleted && index-- == 0) return &t;
    }
    return nullptr;
}

Task *taskById(uint16_t id)
{
    for (auto &t : tasks) if (t.used && !t.deleted && t.id == id) return &t;
    return nullptr;
}

#include "task_sync.h"

Task *addTask(const char *text, CalendarDelivery calendar = CalendarDelivery::None)
{
    if (!*text || strlen(text) >= sizeof(Task::text)) {
        Serial.println("Task text must contain 1 to 159 bytes.");
        setToast("Use 1-159 bytes");
        return nullptr;
    }
    if (!nextTaskId) { setToast("Task IDs exhausted"); return nullptr; }
    for (auto &t : tasks) {
        if (!t.used) {
            Task before = t;
            t = {};
            t.used = true;
            t.id = nextTaskId++;
            t.checked = false;
            t.calendar = calendar;
            strlcpy(t.text, text, sizeof(t.text));
            snprintf(t.clientKey, sizeof(t.clientKey), "%08lx%08lx%08lx%08lx",
                     (unsigned long)esp_random(), (unsigned long)esp_random(),
                     (unsigned long)esp_random(), (unsigned long)esp_random());
            t.changed = calendar == CalendarDelivery::None;
            t.revision = 1;
            time_t now = time(nullptr);
            if (now >= 1700000000) t.createdAt = (int64_t)now * 1000;
            if (calendar != CalendarDelivery::None && !t.createdAt) {
                t.captureBoot = taskBoot;
                t.createdAt = -taskUptimeSeconds() - 1;
            }
            if (!commitTask(t, before)) { setToast("Task save failed"); return nullptr; }
            Serial.printf("Added task #%u\n", t.id);
            setToast(calendar == CalendarDelivery::None ? "Task added!" : "Saved, queued for Muse");
            return &t;
        }
    }
    setToast("Task list full");
    return nullptr;
}

void setChecked(uint16_t id, bool checked)
{
    Task *t = taskById(id);
    if (!t) { Serial.println("No task with that ID."); return; }
    Task before = *t;
    t->checked = checked;
    t->changed = true;
    ++t->revision;
    if (!commitTask(*t, before)) return;
    setToast(checked ? "Nice, done!" : "Unchecked");
    if (checked) react(Mood::Happy);
}

void deleteTask(uint16_t id)
{
    Task *t = taskById(id);
    if (!t) { Serial.println("No task with that ID."); return; }
    Task before = *t;
    t->deleted = true;
    ++t->revision;
    if (t->calendar != CalendarDelivery::None) *t = {};
    if (!commitTask(*t, before)) return;
    if (taskCursor >= taskCount()) taskCursor = 0;
    setToast("Deleted");
}

void printTasks()
{
    Serial.println("--- TASKS ---");
    bool any = false;
    for (auto &t : tasks) {
        if (!t.used || t.deleted) continue;
        Serial.printf("ID %u [%c] %s\n", t.id, t.checked ? 'x' : ' ', t.text);
        if (t.calendar != CalendarDelivery::None) Serial.println(calendarLabel(t.calendar));
        any = true;
    }
    if (!any) Serial.println("No tasks.");
    Serial.printf("%d pending request(s).\n", pendingRequests);
}

