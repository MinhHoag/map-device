#define MAP_MUSE
#include "platform.h"
#include "muse_bridge.h"
#include "task_store.h"

static bool ready, sendOK = true, showingMuseRequest;
static unsigned sends, chats;
static std::string message;
static CalendarResult result = CalendarResult::Waiting;
bool museReadyForTask() { return ready; }
CalendarResult takeCalendarResult() {
    auto value = result;
    result = CalendarResult::Waiting;
    return value;
}
bool sendCalendarRequest(const char *text, const char *key) {
    assert(strstr(text, key));
    message = text;
    if (sendOK) ++sends;
    return sendOK;
}
const char *sendToMuse(const char *) { ++chats; return "Sending"; }
void handleCommand(char *) {}
void requestFullRefresh() {}
#include "calendar_tasks.h"
#include "voice_commands.h"

static void tick() { clockMs += 1000; pollCalendarTasks(); }
static void reboot() {
    for (auto &t : tasks) t = {};
    nextTaskId = 1;
    sendingCalendarId = reviewingCalendarId = 0;
    calendarCompletion = CalendarDelivery::None;
    beginTaskSync();
}

int main() {
    StoredTaskV1 old[MAX_TASKS]{};
    old[0].used = old[63].used = true;
    old[0].id = 3;
    old[63].id = 7;
    strcpy(old[63].text, "legacy");
    taskStorage.putBytes("tasks-v1", old, sizeof(old));
    reboot();
    assert(taskCount() == 2 && !strcmp(taskById(7)->text, "legacy"));
    const char *spoken = "Hey Nachos, add task buy milk for tomorrow";
    taskStorage.fail = true;
    handleVoice(spoken);
    assert(!reviewingCalendarId && !sends && taskCount() == 2);
    taskStorage.fail = false;
    handleVoice(spoken);
    auto id = reviewingCalendarId;
    auto &task = *taskById(id);
    assert(task.calendar == CalendarDelivery::Queued && !strcmp(task.text, "buy milk for tomorrow"));
    assert(!strcmp(calendarStatus(task), "Queued for Muse"));
    auto key = std::string(task.clientKey);
    tick();
    assert(!sends && !chats);
    reboot();
    assert(taskById(id)->clientKey == key && taskById(id)->calendar == CalendarDelivery::Queued);
    handleVoice("ADD TASK Get Museum tickets tomorrow");
    assert(!chats && taskById(reviewingCalendarId)->calendar == CalendarDelivery::Queued);
    deleteTask(reviewingCalendarId);
    handleVoice("ask Muse what time is it");
    assert(chats == 1);
    ready = true;
    taskStorage.fail = true;
    tick();
    assert(!sends && taskById(id)->calendar == CalendarDelivery::Queued);
    taskStorage.fail = false;
    sendOK = false;
    tick();
    reboot(); // Phone disappeared between the readiness check and handoff.
    assert(taskById(id)->calendar == CalendarDelivery::Queued && !sends);
    sendOK = true;
    tick();
    assert(sends == 1 && message.find("buy milk for tomorrow") != message.npos);
    assert(message.find(key) != message.npos && taskById(id)->calendar == CalendarDelivery::CheckMuse);
    tick();
    assert(sends == 1);
    result = CalendarResult::Confirmed;
    taskStorage.fail = true;
    tick();
    taskStorage.fail = false;
    tick();
    reboot();
    assert(taskById(id)->calendar == CalendarDelivery::Confirmed && sends == 1);
    handleVoice("add task Pay rent tomorrow");
    auto uncertain = reviewingCalendarId;
    tick();
    reboot();
    tick();
    assert(sends == 2 && taskById(uncertain)->calendar == CalendarDelivery::CheckMuse);
    assert(applySnapshot("{\"tasks\":[]}"));
    assert(taskById(id)->calendar == CalendarDelivery::Confirmed);
    char prompt[1280];
    Task undated = *taskById(id);
    undated.createdAt = -1;
    undated.captureBoot = taskBoot;
    assert(makeCalendarPrompt(undated, prompt, sizeof(prompt)) && strstr(prompt, "seconds before"));
    undated.captureBoot++;
    assert(makeCalendarPrompt(undated, prompt, sizeof(prompt)) && strstr(prompt, "Capture date unknown"));
    ready = false;
    handleVoice("add task first");
    auto first = reviewingCalendarId;
    deleteTask(id); // Reuse an earlier storage slot for the newer task.
    handleVoice("add task second");
    auto second = reviewingCalendarId;
    reboot();
    tick();
    assert(sends == 2);
    ready = true;
    tick();
    assert(sends == 3 && sendingCalendarId == first);
    ready = false;
    result = CalendarResult::Confirmed;
    tick();
    assert(sends == 3 && taskById(second)->calendar == CalendarDelivery::Queued);
    ready = true;
    tick();
    assert(sends == 4 && sendingCalendarId == second);
    ready = false;
    result = CalendarResult::Unsent;
    tick();
    reboot();
    assert(taskById(second)->calendar == CalendarDelivery::Queued);
    ready = true;
    tick();
    assert(sends == 5 && sendingCalendarId == second);
    puts("PASS: calendar voice routing, migration, durable queue, ordered reconnect, receipt and date context.");
}
