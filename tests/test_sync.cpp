#include "platform.h"
#include "task_store.h"
std::string voiceCommand;
void handleCommand(char *text) { voiceCommand = text; }
#include "voice_commands.h"

void reset()
{
    for (auto &t : tasks) t = {};
    nextTaskId = 1; taskGeneration = 0; pendingRequests = 0;
    storageReady = true; taskStorage.fail = false;
    taskStorage.blob.clear();
    syncRequested = true; syncInFlight = false;
    clockMs = 10000; lastSyncAttempt = 0; lastFetchAttempt = 0; fetchAfterFailure = false;
    WiFi.connected = WL_CONNECTED;
    calls.clear(); replies.clear();
    if (syncJobs) delete syncJobs;
    if (syncResults) delete syncResults;
    syncJobs = xQueueCreate(1, sizeof(SyncJob));
    syncResults = xQueueCreate(1, sizeof(SyncResult));
}

void runWorker()
{
    try { syncWorker(nullptr); } catch (WorkerDone &) {}
    assert(replies.empty());
}

int main()
{
    reset();
    addTask("Buy milk");
    assert(taskCount() == 1 && pendingRequests == 1);
    std::string key = tasks[0].clientKey;
    assert(key.size() == 32);
    for (auto &t : tasks) t = {};
    beginTaskSync();
    assert(taskCount() == 1 && pendingRequests == 1 && tasks[0].clientKey == key);
    taskStorage.fail = true;
    setChecked(1, true);
    assert(!taskById(1)->checked);
    deleteTask(1);
    assert(taskCount() == 1);
    addTask("Must not be saved");
    assert(taskCount() == 1);
    taskStorage.fail = false;

    // Offline edits issue no HTTP; reconnect uploads with proper JSON escaping.
    reset();
    WiFi.connected = 0;
    addTask("Quote \" and \\ slash");
    pollTaskSync();
    assert(calls.empty() && syncJobs->items.empty());
    WiFi.connected = WL_CONNECTED;
    pollTaskSync();
    replies = {{200, "[]"}, {201, "{\"id\":\"200\"}"}};
    runWorker();
    assert(calls[0].method == "GET" && calls[1].method == "POST");
    cJSON *payload = cJSON_Parse(calls[1].body.c_str());
    assert(payload && !strcmp(jsonString(payload, "text"), "Quote \" and \\ slash"));
    assert(!strcmp(jsonString(payload, "userId"), "9"));
    assert(strlen(jsonString(payload, "clientRequestId")) == 32);
    cJSON_Delete(payload);

    // A checkbox edit made during a POST remains pending after its response.
    setChecked(1, true);
    pollTaskSync();
    assert(!strcmp(tasks[0].serverId, "200") && tasks[0].changed);
    replies = {{200, "{\"id\":\"200\",\"checked\":true}"}};
    runWorker();
    assert(calls.back().method == "PUT");
    pollTaskSync();
    assert(!tasks[0].changed && pendingRequests == 0);

    // Lost POST response: recover its ID and PUT the latest checkbox, no duplicate POST.
    reset();
    addTask("Reconnect test");
    pollTaskSync();
    replies = {{200, "[]"}, {-1, ""}};
    runWorker(); pollTaskSync();
    assert(pendingRequests == 1 && !tasks[0].serverId[0]);
    // A failed write allows a server refresh before retrying it.
    clockMs += 5000; pollTaskSync();
    replies = {{200, "{\"tasks\":[]}"}};
    setChecked(1, true);
    runWorker(); pollTaskSync();
    assert(pendingRequests == 1); // New offline task survives an empty backend.
    clockMs += 5000; pollTaskSync();
    String recovered = String("[{\"id\":\"201\",\"clientRequestId\":\"") + tasks[0].clientKey + "\"}]";
    replies = {{200, recovered}, {200, "{\"id\":\"201\"}"}};
    runWorker();
    assert(calls.back().method == "PUT" && calls.back().body == "{\"checked\":true}");
    pollTaskSync();
    assert(!strcmp(tasks[0].serverId, "201") && !tasks[0].changed);

    // Repeated DELETE is safe after a lost response. The tombstone survives offline.
    reset();
    assert(applySnapshot("{\"tasks\":[{\"id\":\"93\",\"text\":\"Existing\",\"checked\":false}]}"));
    deleteTask(tasks[0].id);
    assert(taskCount() == 0 && pendingRequests == 1);
    pollTaskSync();
    replies = {{404, "{}"}};
    runWorker(); pollTaskSync();
    assert(!tasks[0].used && pendingRequests == 0);

    // Bad/oversized snapshots never clear a valid cached list.
    reset();
    const char *snapshot = "{\"tasks\":[{\"id\":\"93\",\"text\":\"Existing\",\"checked\":false}]}";
    assert(applySnapshot(snapshot));
    assert(!applySnapshot("{\"tasks\":[{\"id\":\"bad\",\"text\":\"x\",\"checked\":false}]}"));
    assert(!applySnapshot("{}") && taskCount() == 1);
    taskStorage.fail = true;
    assert(!applySnapshot("{\"tasks\":[]}") && taskCount() == 1);
    taskStorage.fail = false;

    // An in-flight refresh must not erase an edit made after GET started.
    syncRequested = true; pollTaskSync();
    setChecked(tasks[0].id, true);
    replies = {{200, snapshot}};
    runWorker(); pollTaskSync();
    assert(tasks[0].checked && tasks[0].changed);
    reset();
    assert(applySnapshot(snapshot));
    setChecked(tasks[0].id, true);
    addTask("Keep offline task");
    assert(applySnapshot("{\"tasks\":[]}"));
    assert(taskCount() == 1 && !tasks[0].serverId[0] && pendingRequests == 1);
    reset();
    assert(applySnapshot("{\"tasks\":[{\"id\":\"93\",\"text\":\"Milk\",\"checked\":false}]}"));
    assert(tasks[0].id != 93);
    handleVoice("complete task ninety three"); assert(tasks[0].checked);
    handleVoice("uncheck task 93."); assert(!tasks[0].checked);
    handleVoice("mark task nine three as done"); assert(tasks[0].checked);
    handleVoice("u uncheck task ninety three"); assert(!tasks[0].checked);
    handleVoice("complete task ninety three"); assert(tasks[0].checked);
    handleVoice("delete task 999"); assert(taskCount() == 1);
    handleVoice("complete task"); assert(taskCount() == 1);
    handleVoice("add task Bread"); assert(taskCount() == 2);
    handleVoice("delete task 93"); assert(taskCount() == 1 && tasks[0].deleted);
    handleVoice("set timer for five minutes"); assert(voiceCommand == "timer 5m");
    handleVoice("pause timer one"); assert(voiceCommand == "pause 1");
    handleVoice("resume timer one"); assert(voiceCommand == "resume 1");
    handleVoice("cancel timer one"); assert(voiceCommand == "cancel 1");
    // Stray leading words from the recognizer, and "set a timer".
    handleVoice("set a timer for ten minutes"); assert(voiceCommand == "timer 10m");
    handleVoice("start the timer for thirty seconds"); assert(voiceCommand == "timer 30s");
    handleVoice("is pause timer one"); assert(voiceCommand == "pause 1");
    handleVoice("uh um resume timer two"); assert(voiceCommand == "resume 2");
    voiceCommand.clear();
    handleVoice("one two three pause timer one"); assert(voiceCommand.empty());  // at most two skipped
    puts("PASS: offline save/reload, storage rollback, upload, in-flight edits, retry recovery, delete, snapshot validation.");
}
