#pragma once

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <time.h>
#include <cJSON.h>
#include "backend_ca.h"
#include "sync_clock.h"
#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

constexpr const char *BACKEND_URL = MAP_BACKEND_URL;
const String TASKS_URL = String(BACKEND_URL) + "/tasks";
volatile uint8_t wifiLastDisconnectReason = 0;
Preferences taskStorage;
bool storageReady = false;
uint32_t taskBoot = 0;
int64_t taskUptimeSeconds()
{
#ifdef ARDUINO
    return esp_timer_get_time() / 1000000;
#else
    return millis() / 1000;
#endif
}
uint32_t taskGeneration = 0;
bool syncRequested = true;
uint32_t lastSyncAttempt = 0;
uint32_t lastFetchAttempt = 0;
bool fetchAfterFailure = false;

enum class SyncKind { Fetch, Create, Update, Delete };
struct SyncJob {
    SyncKind kind;
    uint16_t localId;
    uint32_t revision;
    uint32_t generation;
    char serverId[32];
    char clientKey[33];
    char text[160];
    bool checked;
    int64_t createdAt;
};
struct SyncResult {
    SyncJob job;
    bool ok;
    char serverId[32];
    char *snapshot;
};
QueueHandle_t syncJobs = nullptr;
QueueHandle_t syncResults = nullptr;
bool syncInFlight = false;

void recountPending()
{
    pendingRequests = 0;
    for (const auto &t : tasks)
        if (t.used && t.calendar == CalendarDelivery::None && (t.changed || t.deleted || !t.serverId[0])) ++pendingRequests;
    dirty = true;
}

bool saveTasks()
{
    if (!storageReady || taskStorage.putBytes("tasks-v2", tasks, sizeof(tasks)) != sizeof(tasks)) {
        Serial.println("Task storage failed; change was not accepted.");
        return false;
    }
    return true;
}

// Persist first, so an accepted offline edit survives a power cycle.
bool commitTask(Task &task, const Task &before)
{
    if (!saveTasks()) { task = before; return false; }
    ++taskGeneration;
    recountPending();
    syncRequested = true;
    return true;
}

bool validServerId(const char *id)
{
    if (!id || !*id || strlen(id) >= sizeof(Task::serverId)) return false;
    for (const char *p = id; *p; ++p) if (!isdigit((unsigned char)*p)) return false;
    return true;
}

const char *jsonString(const cJSON *obj, const char *key)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(value) ? value->valuestring : nullptr;
}

bool ensureBackendClock()
{
    if (time(nullptr) >= 1700000000) return true;
#ifdef ARDUINO
    // Like NTP, this unauthenticated bootstrap sets time only; API TLS stays verified.
    WiFiClient client;
    HTTPClient http;
    http.setConnectTimeout(5000);
    http.setTimeout(5000);
    String clockUrl = BACKEND_URL;
    clockUrl.replace("https://", "http://");
    if (!http.begin(client, clockUrl)) return false;
    const char *headers[] = {"Date"};
    http.collectHeaders(headers, 1);
    int status = http.sendRequest("HEAD");
    String date = http.header("Date");
    http.end();
    struct tm parsed;
    if (status > 0 && parseHttpClock(date.c_str(), &parsed)) {
        time_t epoch = mktime(&parsed); // configTime configures UTC.
        if (epoch >= 1700000000) {
            timeval tv = {epoch, 0};
            if (settimeofday(&tv, nullptr) == 0) {
                Serial.println("[SYNC] Clock set automatically from HTTP date; HTTPS validation enabled.");
                return true;
            }
        }
    }
    Serial.println("[SYNC] Automatic clock unavailable; retrying in background.");
#endif
    return false;
}

// This runs only in the network task; buttons, timers and audio keep running.
int backendRequest(const char *method, const String &url, const char *body, String &response)
{
    if (!ensureBackendClock()) return -1;
    WiFiClientSecure client;
    client.setCACert(BACKEND_CA);
    client.setHandshakeTimeout(15);
    HTTPClient http;
    http.setConnectTimeout(15000);
    http.setTimeout(5000);
    http.useHTTP10(true);
    if (!http.begin(client, url)) return -1;
    if (body) http.addHeader("Content-Type", "application/json");
    int status = body ? http.sendRequest(method, (uint8_t *)body, strlen(body)) : http.sendRequest(method);
    if (status > 0) response = http.getString();
#ifdef ARDUINO
    if (status < 0) {
        char error[160] = {};
        int tls = client.lastError(error, sizeof(error));
        Serial.printf("[SYNC] Transport: %s; TLS=%d %s\n", HTTPClient::errorToString(status).c_str(), tls, error);
    }
#endif
    http.end();
    if (status < 200 || status >= 300) Serial.printf("Backend %s: HTTP %d\n", method, status);
    return status;
}

void syncWorker(void *)
{
    SyncJob job;
    for (;;) {
        if (xQueueReceive(syncJobs, &job, portMAX_DELAY) != pdTRUE) continue;
        SyncResult result = {};
        result.job = job;
        String response;
        if (job.kind == SyncKind::Fetch) {
            int status = backendRequest("GET", BACKEND_URL, nullptr, response);
            if (status == 200) {
                result.snapshot = strdup(response.c_str());
                result.ok = result.snapshot != nullptr;
            }
        } else if (job.kind == SyncKind::Delete) {
            int status = backendRequest("DELETE", String(TASKS_URL) + "/" + job.serverId, nullptr, response);
            result.ok = (status >= 200 && status < 300) || status == 404;
        } else {
            bool canWrite = true;
            if (job.kind == SyncKind::Create) {
                // Recover a POST whose response was lost, including after a reboot.
                int status = backendRequest("GET", TASKS_URL, nullptr, response);
                cJSON *rows = status == 200 ? cJSON_Parse(response.c_str()) : nullptr;
                canWrite = cJSON_IsArray(rows);
                cJSON *row;
                cJSON_ArrayForEach(row, rows) {
                    const char *key = jsonString(row, "clientRequestId");
                    const char *id = jsonString(row, "id");
                    if (key && !strcmp(key, job.clientKey) && validServerId(id)) {
                        strlcpy(result.serverId, id, sizeof(result.serverId));
                        break;
                    }
                }
                cJSON_Delete(rows);
            }
            if (!result.ok && canWrite) {
                cJSON *body = cJSON_CreateObject();
                cJSON_AddBoolToObject(body, "checked", job.checked);
                bool recovering = result.serverId[0];
                if (job.kind == SyncKind::Create && !recovering) {
                    cJSON_AddStringToObject(body, "text", job.text);
                    cJSON_AddStringToObject(body, "userId", "9");
                    cJSON_AddBoolToObject(body, "pushed", false);
                    int64_t now = (int64_t)time(nullptr) * 1000;
                    cJSON_AddNumberToObject(body, "createdAt", job.createdAt ? job.createdAt : now);
                    cJSON_AddStringToObject(body, "clientRequestId", job.clientKey);
                }
                char *payload = cJSON_PrintUnformatted(body);
                cJSON_Delete(body);
                if (payload) {
                    String url = TASKS_URL;
                    if (job.kind == SyncKind::Update || recovering)
                        url += String("/") + (recovering ? result.serverId : job.serverId);
                    int status = backendRequest(job.kind == SyncKind::Create && !recovering ? "POST" : "PUT", url, payload, response);
                    cJSON_free(payload);
                    cJSON *row = status >= 200 && status < 300 ? cJSON_Parse(response.c_str()) : nullptr;
                    const char *id = jsonString(row, "id");
                    result.ok = validServerId(id);
                    if (result.ok) strlcpy(result.serverId, id, sizeof(result.serverId));
                    cJSON_Delete(row);
                }
            }
        }
        xQueueSend(syncResults, &result, portMAX_DELAY);
    }
}

bool applySnapshot(const char *json)
{
    cJSON *root = cJSON_Parse(json);
    cJSON *rows = cJSON_GetObjectItemCaseSensitive(root, "tasks");
    bool valid = cJSON_IsArray(rows) && cJSON_GetArraySize(rows) <= MAX_TASKS;
    Task *incoming = valid ? new (std::nothrow) Task[MAX_TASKS]() : nullptr;
    valid = valid && incoming;
    int index = 0;
    cJSON *row;
    if (valid) cJSON_ArrayForEach(row, rows) {
        const char *id = jsonString(row, "id");
        const char *text = jsonString(row, "text");
        const cJSON *checked = cJSON_GetObjectItemCaseSensitive(row, "checked");
        if (!validServerId(id) || !text || !*text || strlen(text) >= sizeof(Task::text) || !cJSON_IsBool(checked)) {
            valid = false;
            break;
        }
        for (int i = 0; i < index; ++i) if (!strcmp(incoming[i].serverId, id)) valid = false;
        if (!valid) break;
        Task &t = incoming[index++];
        t.used = true;
        for (const auto &old : tasks) if (old.used && !strcmp(old.serverId, id)) t.id = old.id;
        if (!t.id) t.id = nextTaskId++;
        strlcpy(t.serverId, id, sizeof(t.serverId));
        strlcpy(t.text, text, sizeof(t.text));
        t.checked = cJSON_IsTrue(checked);
        const cJSON *created = cJSON_GetObjectItemCaseSensitive(row, "createdAt");
        if (cJSON_IsNumber(created)) t.createdAt = (int64_t)created->valuedouble;
    }
    // Server deletions win for known IDs; retain unsynced new tasks and edits to surviving IDs.
    if (valid) for (const auto &old : tasks) if (old.used) {
        if (!old.serverId[0]) {
            if (index >= MAX_TASKS) { valid = false; break; }
            incoming[index++] = old;
        } else if (old.changed || old.deleted) {
            for (int i = 0; i < index; ++i)
                if (!strcmp(incoming[i].serverId, old.serverId)) incoming[i] = old;
        }
    }
    if (valid && storageReady && taskStorage.putBytes("tasks-v2", incoming, sizeof(tasks)) == sizeof(tasks)) {
        memcpy(tasks, incoming, sizeof(tasks));
        taskCursor = 0;
        recountPending();
        Serial.printf("Backend synced: %d task(s).\n", index);
    } else {
        valid = false;
        Serial.println("Snapshot rejected (invalid data, capacity or storage); local tasks kept.");
    }
    delete[] incoming;
    cJSON_Delete(root);
    return valid;
}

void beginTaskSync()
{
    taskBoot = esp_random();
    storageReady = taskStorage.begin("map-tasks", false);
    if (storageReady) {
        const size_t size = taskStorage.getBytesLength("tasks-v2");
        const size_t oldSize = size ? 0 : taskStorage.getBytesLength("tasks-v1");
        if (size) {
            storageReady = size == sizeof(tasks) && taskStorage.getBytes("tasks-v2", tasks, size) == size;
        } else if (oldSize == MAX_TASKS * sizeof(StoredTaskV1)) {
            // Expand backwards in place. New writes use v2 and leave the original blob intact.
            storageReady = taskStorage.getBytes("tasks-v1", tasks, oldSize) == oldSize;
            for (int i = MAX_TASKS - 1; storageReady && i >= 0; --i) {
                StoredTaskV1 old;
                memcpy(&old, reinterpret_cast<const uint8_t *>(tasks) + i * sizeof(old), sizeof(old));
                tasks[i] = {};
                static_cast<StoredTaskV1 &>(tasks[i]) = old;
            }
        } else if (oldSize) storageReady = false;
        if (!storageReady) { Serial.println("Task storage unreadable"); return; }
        for (const auto &t : tasks) if (t.used && t.id >= nextTaskId) nextTaskId = t.id + 1;
    }
    recountPending();
    if (!*MAP_WIFI_SSID) {
        Serial.println("Offline: fill in src/secrets.h with your hotspot credentials.");
        return;
    }
    syncJobs = xQueueCreate(1, sizeof(SyncJob));
    syncResults = xQueueCreate(1, sizeof(SyncResult));
    if (!syncJobs || !syncResults || xTaskCreate(syncWorker, "backend", 12288, nullptr, 1, nullptr) != pdPASS) {
        Serial.println("Backend worker could not start; local tasks still work.");
        return;
    }
#ifdef ARDUINO
    WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
        wifiLastDisconnectReason = info.wifi_sta_disconnected.reason;
        Serial.printf("[WIFI] Disconnected; reason=%u\n", (unsigned)wifiLastDisconnectReason);
    }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
#endif
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(MAP_WIFI_SSID, MAP_WIFI_PASSWORD);
    configTime(0, 0, "pool.ntp.org", "time.google.com");
    Serial.println("Connecting to hotspot in background.");
}

void pollTaskSync()
{
    SyncResult result;
    if (syncResults && xQueueReceive(syncResults, &result, 0) == pdTRUE) {
        syncInFlight = false;
        if (result.ok && result.job.kind == SyncKind::Fetch) {
            if (result.job.generation == taskGeneration)
                syncRequested = !applySnapshot(result.snapshot);
        } else if (result.ok) {
            for (auto &t : tasks) if (t.used && t.id == result.job.localId) {
                Task before = t;
                if (result.job.kind == SyncKind::Delete) t = {};
                else {
                    strlcpy(t.serverId, result.serverId, sizeof(t.serverId));
                    if (t.revision == result.job.revision) t.changed = false;
                }
                if (!saveTasks()) t = before;
                recountPending();
                syncRequested = true;
                break;
            }
            Serial.println("Backend accepted task change.");
        }
        if (!result.ok && result.job.kind != SyncKind::Fetch) fetchAfterFailure = true;
        free(result.snapshot);
        // Drain successful changes quickly; back off when the network/API fails.
        if (result.ok) lastSyncAttempt = millis() - 5000;
    }
    if (!syncJobs || syncInFlight) return;
    if (WiFi.status() != WL_CONNECTED) {
        static uint32_t lastReconnect = 0;
        if (millis() - lastReconnect > 30000) { lastReconnect = millis(); WiFi.reconnect(); }
        return;
    }
    if (millis() - lastSyncAttempt < 5000) return;
    SyncJob job = {};
    bool found = false;
    for (auto &t : tasks) if (t.used && t.calendar == CalendarDelivery::None && (t.changed || t.deleted || !t.serverId[0])) {
        job.kind = !t.serverId[0] ? SyncKind::Create : t.deleted ? SyncKind::Delete : SyncKind::Update;
        job.localId = t.id;
        job.revision = t.revision;
        job.checked = t.checked;
        job.createdAt = t.createdAt;
        strlcpy(job.serverId, t.serverId, sizeof(job.serverId));
        strlcpy(job.clientKey, t.clientKey, sizeof(job.clientKey));
        strlcpy(job.text, t.text, sizeof(job.text));
        found = true;
        break;
    }
    if (fetchAfterFailure || millis() - lastFetchAttempt >= 30000) found = false;
    if (!found) {
        if (!fetchAfterFailure && !syncRequested && millis() - lastSyncAttempt < 30000) return;
        fetchAfterFailure = false;
        lastFetchAttempt = millis();
        job.kind = SyncKind::Fetch;
        job.generation = taskGeneration;
    }
    lastSyncAttempt = millis();
    syncInFlight = xQueueSend(syncJobs, &job, 0) == pdTRUE;
}
