#ifdef MAP_MUSE
#include <Arduino.h>
#include <Preferences.h>
#include <NimBLEDevice.h>
#include <atomic>
#include <esp_system.h>
#include <mgcommands.h>
#include <mg_device_session.h>
#include <mg_link_setup.h>
#include <mg_token_proof.h>
#include "muse_bridge.h"
#include "muse_build_token.h"

static mgls_t setupLink;
static mgtp_t proof;
static mgds_t session;
static mgds_data_t sessionData;
static char nodeId[20], deviceName[30];
static uint8_t address[6];
static Preferences storage;
static SemaphoreHandle_t mutex;
static uint16_t connection = BLE_HS_CONN_HANDLE_NONE, attMtu = 23;
static NimBLECharacteristic *setupRx, *setupTx, *control, *dataChannel;
static bool subscribedSetup, subscribedControl, subscribedData, statusRequested;
static uint8_t statusPart;
struct IncomingWrite {
    bool setup;
    uint16_t length;
    uint8_t data[244]; // Local ATT MTU is 247 including the three-byte header.
};
static QueueHandle_t incoming;
static bool rxOverflow;
// A late screen refresh or button release must never approve a subsequent prompt.
static std::atomic<uint32_t> prompt{0}, displayedPrompt{0}, confirmedPrompt{0};
static uint32_t nextPromptId = 0;
static std::atomic<const char *> feedback{"Muse unavailable"};
static const char *const sdkToken = MAP_MUSE_SDK_TOKEN;

static void report(const char *message)
{
    feedback.store(message);
    Serial.printf("[MUSE] %s\n", message);
}
#include "muse_chat.h"

// A single atomic NVS blob keeps the tokens, proof key and expiry in step.
struct Credentials {
    uint8_t key[32];
    uint16_t length[2];
    uint64_t expiry;
    char access[MGLS_ACCESS_TOKEN_MAX], refresh[MGLS_REFRESH_TOKEN_MAX];
};
static Credentials *credentials;
static uint8_t *updateBuffer;
static bool paired() { return credentials->length[0] && credentials->length[1]; }

static int replaceCredentials(const char *access, size_t a, const char *refresh, size_t r,
                              const uint8_t *key, uint64_t expiry)
{
    if (!a || !r || a > sizeof(credentials->access) || r > sizeof(credentials->refresh)) return -1;
    auto next = static_cast<Credentials *>(ps_calloc(1, sizeof(Credentials)));
    if (!next) return -1;
    next->length[0] = a;
    next->length[1] = r;
    next->expiry = expiry;
    memcpy(next->access, access, a);
    memcpy(next->refresh, refresh, r);
    memcpy(next->key, key, sizeof(next->key));
    bool saved = storage.putBytes("pair", next, sizeof(*next)) == sizeof(*next);
    if (saved) {
        if (paired() && memcmp(credentials->key, next->key, sizeof(next->key)))
            museChat::clearPending();
        *credentials = *next;
    }
    mgseal_wipe(next, sizeof(*next));
    free(next);
    return saved ? 0 : -1;
}

static int eraseCredentials(void *)
{
    if (storage.isKey("pair") && !storage.remove("pair")) return -1;
    museChat::clearPending();
    mgseal_wipe(credentials, sizeof(*credentials));
    mgtp_reset(&proof);
    return 0;
}

static int randomBytes(void *, uint8_t *buf, size_t n) { esp_fill_random(buf, n); return 0; }
static int getKey(void *, uint8_t *out)
{
    if (!paired()) return MGDS_NONE;
    memcpy(out, credentials->key, 32);
    return 0;
}

static int notify(NimBLECharacteristic *ch, bool subscribed, const uint8_t *buf, size_t n)
{
    if (!subscribed || connection == BLE_HS_CONN_HANDLE_NONE || n > attMtu - 3u) return -1;
    os_mbuf *packet = ble_hs_mbuf_from_flat(buf, n);
    if (!packet) return MGLS_AGAIN;
    int rc = ble_gattc_notify_custom(connection, ch->getHandle(), packet);
    if (!rc) return MGLS_OK;
    return rc == BLE_HS_ENOMEM || rc == BLE_HS_EBUSY || rc == BLE_HS_EAGAIN ? MGLS_AGAIN : -1;
}
static int notifyControl(void *, const uint8_t *buf, size_t n) { return notify(control, subscribedControl, buf, n); }
static void dropConnection(void *)
{
    if (connection != BLE_HS_CONN_HANDLE_NONE) NimBLEDevice::getServer()->disconnect(connection);
}

static bool configureProtocol()
{
    static mgls_config_t link{};
    link.bd_addr = address;
    link.node_id = nodeId;
    link.firmware_version = "1";
    link.mgcommands = 1;
    link.borrow = [](void *, size_t n) { return ps_malloc(n); };
    link.release = [](void *, void *ptr) { free(ptr); };
    link.notify = [](void *, const uint8_t *buf, size_t n) { return notify(setupTx, subscribedSetup, buf, n); };
    link.random = randomBytes;
    link.disconnect = dropConnection;
    link.set_up = [](void *) { return paired(); };
    link.may_prompt = [](void *, uint32_t since) { return since >= MGLS_RESETUP_PROMPT_MS; };
    link.sdk_token = [](void *, size_t *n) -> const char * { *n = strlen(sdkToken); return *n ? sdkToken : nullptr; };
    link.commit = [](void *, const mgls_credentials_t *set) {
        mgds_reset(&session, true);
        return replaceCredentials(set->access_token, set->access_len, set->refresh_token, set->refresh_len, set->k, 0);
    };
    link.erase = [](void *ctx) { mgds_reset(&session, true); return eraseCredentials(ctx); };
    link.event = [](void *, mgls_event ev) {
        if (ev == MGLS_EV_CONFIRM_ARMED) {
            if (++nextPromptId == 0) ++nextPromptId;
            prompt = nextPromptId;
        } else if (ev == MGLS_EV_SESSION_ENDED || ev == MGLS_EV_CONFIRM_TIMEOUT || ev == MGLS_EV_CONFIRMED) {
            prompt = 0;
        } else if (ev == MGLS_EV_PROVISIONED || ev == MGLS_EV_UNPAIRED) {
            mgtp_reset(&proof);
            report(ev == MGLS_EV_PROVISIONED ? "Muse paired" : "Muse unpaired");
        } else if (ev == MGLS_EV_NO_SDK_TOKEN) report("SDK token needed");
    };
    static mgtp_platform_t tokenProof{};
    tokenProof.get_k = [](void *ctx, uint8_t *out) { return paired() ? getKey(ctx, out) : MGTP_NO_TOKEN; };
    tokenProof.send = notifyControl;
    tokenProof.random = randomBytes;
    tokenProof.clear = link.erase;
    mgtp_init(&proof, &tokenProof);
    static mgds_port_t port{};
    port.data = &sessionData;
    port.max_message = 8192;
    port.window = 4096;
    port.send = notifyControl;
    port.mtu = [](void *) { return attMtu; };
    port.encrypted = port.recovery = port.busy = [](void *) { return false; };
    port.proven = [](void *) { return mgtp_matched(&proof); };
    port.take_nonces = [](void *, uint8_t *client, uint8_t *device) { return mgtp_take_nonces(&proof, client, device); };
    port.get_k = getKey;
    port.node_id = [](void *, char *out, uint8_t *len) { *len = strlen(nodeId); memcpy(out, nodeId, *len + 1); return 0; };
    port.token_len = [](void *, int which, uint16_t *n) { *n = credentials->length[which]; return 0; };
    port.token_read = [](void *, int which, uint16_t off, uint8_t *buf, size_t n) {
        if (off + n > credentials->length[which]) return -1;
        memcpy(buf, (which ? credentials->refresh : credentials->access) + off, n);
        return 0;
    };
    port.borrow = [](void *, size_t n) { return updateBuffer = static_cast<uint8_t *>(ps_malloc(n)); };
    port.release = [](void *) { free(updateBuffer); updateBuffer = nullptr; };
    port.expires = [](void *, uint64_t *at) { *at = credentials->expiry; return *at != 0; };
    port.commit_expires = [](void *, const char *a, uint16_t al, const char *r, uint16_t rl, uint64_t expiry) {
        return replaceCredentials(a, al, r, rl, credentials->key, expiry);
    };
    port.clear = eraseCredentials;
    port.data_state = museChat::state;
    port.data_message = museChat::receive;
    port.data_sent = museChat::frameSent;
    mgds_init(&session, &port);
    uint8_t *rx = static_cast<uint8_t *>(ps_malloc(port.max_message));
    if (!rx) return false;
    mgds_data_attach(&session, rx, port.max_message);
    return mgls_init(&setupLink, &link) == MGLS_OK;
}

static void sendStatus()
{
    if (!statusRequested || !subscribedControl || !subscribedData) return;
    const uint8_t type[] = {mg_command_change_data_type, mg_data_type_unknown};
    const uint8_t commands[] = {mg_command_supported_features, mg_command_request_status,
                                mg_command_token_proof, mg_command_session};
    const uint8_t caps[] = {mg_command_supported_features, mg_command_sub_feature, mg_command_session, MGDS_CAPS};
    const uint8_t *parts[] = {type, commands, caps};
    const size_t sizes[] = {sizeof(type), sizeof(commands), sizeof(caps)};
    while (statusPart < 3 && !notifyControl(nullptr, parts[statusPart], sizes[statusPart])) ++statusPart;
    if (statusPart == 3) statusRequested = false;
}

class Lock {
public:
    Lock() { xSemaphoreTake(mutex, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(mutex); }
};
static std::atomic<bool> advertise{true};
class ServerEvents : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer *, ble_gap_conn_desc *desc) override {
        Lock lock;
        connection = desc->conn_handle;
        attMtu = 23;
        mgtp_reset(&proof);
        mgls_connected(&setupLink, millis());
    }
    void onMTUChange(uint16_t value, ble_gap_conn_desc *) override {
        Lock lock;
        attMtu = value;
        mgls_mtu_changed(&setupLink, value);
    }
    void onDisconnect(NimBLEServer *, ble_gap_conn_desc *) override {
        Lock lock;
        connection = BLE_HS_CONN_HANDLE_NONE;
        xQueueReset(incoming);
        rxOverflow = false;
        subscribedSetup = subscribedControl = subscribedData = statusRequested = false;
        prompt = 0;
        mgds_reset(&session, false);
        mgtp_reset(&proof);
        mgls_disconnected(&setupLink);
        advertise = true;
    }
};
class CharacteristicEvents : public NimBLECharacteristicCallbacks {
    void onSubscribe(NimBLECharacteristic *ch, ble_gap_conn_desc *, uint16_t value) override {
        Lock lock;
        if (ch == setupTx) subscribedSetup = value & 1;
        if (ch == control) subscribedControl = value & 1;
        if (ch == dataChannel) subscribedData = value & 1;
    }
    void onRead(NimBLECharacteristic *ch, ble_gap_conn_desc *) override {
        if (ch != setupTx) return;
        Lock lock;
        char value[40];
        size_t n = mgls_read_status(&setupLink, value, sizeof(value));
        ch->setValue(reinterpret_cast<uint8_t *>(value), n);
    }
    void onWrite(NimBLECharacteristic *ch, ble_gap_conn_desc *desc) override {
        auto value = ch->getValue();
        Lock lock;
        if (connection != desc->conn_handle || !value.size()) return;
        if (ch != setupRx && ch != control) return;
        IncomingWrite write{};
        write.setup = ch == setupRx;
        write.length = value.size();
        if (write.length > sizeof(write.data)) { rxOverflow = true; return; }
        memcpy(write.data, value.data(), write.length);
        if (!xQueueSend(incoming, &write, 0)) rxOverflow = true;
    }
};

static void processWrite(const IncomingWrite &write)
{
    const uint8_t *p = write.data;
    size_t n = write.length;
    if (write.setup) {
        mgls_rx(&setupLink, p, n);
        mgls_poll(&setupLink, millis());
        return;
    }
    switch (*p) {
    case mg_command_token_proof:
        if (n > 1 && p[1] == mg_token_proof_challenge) mgds_reset(&session, true);
        mgtp_rx(&proof, p + 1, n - 1);
        break;
    case mg_command_session: mgds_rx(&session, p, n, millis()); break;
    case mg_command_request_status: statusRequested = true; statusPart = 0; break;
    default:
        const uint8_t error[] = {mg_command_error, *p, 1, mg_error_code_unsupported, 0};
        notifyControl(nullptr, error, sizeof(error));
    }
}

static void advertiseMuse(bool established)
{
    auto adv = NimBLEDevice::getAdvertising();
    NimBLEAdvertisementData ad, scan;
    if (established) {
        ad.setFlags(6);
        ad.setCompleteServices(NimBLEUUID(MG_SERVICE_UUID));
    } else {
        uint8_t bytes[31];
        size_t n = mgls_adv_build(bytes, sizeof(bytes), false);
        ad.addData(reinterpret_cast<char *>(bytes), n);
    }
    scan.setName(deviceName);
    adv->setAdvertisementData(ad);
    adv->setScanResponseData(scan);
    adv->start();
}

static std::atomic<bool> serviceRunning{false};

static void serviceTask(void *)
{
    for (;;) {
        bool start = false, established = false;
        {
            Lock lock;
            if (advertise.exchange(false) && connection == BLE_HS_CONN_HANDLE_NONE) {
                start = true;
                established = paired();
            }
            if (rxOverflow) {
                xQueueReset(incoming);
                dropConnection(nullptr);
            } else {
                IncomingWrite write;
                while (xQueueReceive(incoming, &write, 0)) processWrite(write);
            }
            const uint32_t confirmation = confirmedPrompt.exchange(0);
            if (confirmation && confirmation == prompt.load())
                mgls_press_key(&setupLink, MGLS_KEY_OTHER);
            mgls_poll(&setupLink, millis());
            sendStatus();
            mgds_poll(&session, millis());
            museChat::poll();
            if (paired() && subscribedControl && subscribedData) {
                if (const char *status = museChat::drainPending()) report(status);
            }
        }
        if (start) advertiseMuse(established);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void beginMuse()
{
    credentials = static_cast<Credentials *>(ps_calloc(1, sizeof(Credentials)));
    museChat::work = static_cast<museChat::Workspace *>(ps_calloc(1, sizeof(museChat::Workspace)));
    mutex = xSemaphoreCreateMutex();
    incoming = xQueueCreate(16, sizeof(IncomingWrite));
    if (!incoming || !mutex || !credentials || !museChat::work || !storage.begin("nachos-muse", false)) return;
    if (storage.isKey("pair") &&
        (storage.getBytes("pair", credentials, sizeof(*credentials)) != sizeof(*credentials) ||
         !paired() || credentials->length[0] > sizeof(credentials->access) ||
         credentials->length[1] > sizeof(credentials->refresh))) {
        report("Muse storage error");
        return;
    }
    esp_read_mac(address, ESP_MAC_BT);
    snprintf(nodeId, sizeof(nodeId), "homelink-%02x%02x%02x", address[3], address[4], address[5]);
    mgls_format_name(deviceName, sizeof(deviceName), "Nachos", address);
    if (!configureProtocol()) return;
    NimBLEDevice::init(deviceName);
    NimBLEDevice::setMTU(247);
    auto server = NimBLEDevice::createServer();
    static ServerEvents serverEvents;
    static CharacteristicEvents events;
    server->setCallbacks(&serverEvents, false);
    server->advertiseOnDisconnect(false);
    auto setup = server->createService(MGLS_SERVICE_UUID);
    setupRx = setup->createCharacteristic(MGLS_RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
    setupTx = setup->createCharacteristic(MGLS_TX_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
    auto gadget = server->createService(MG_SERVICE_UUID);
    control = gadget->createCharacteristic(MG_CONTROL_UUID, NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::NOTIFY);
    dataChannel = gadget->createCharacteristic(MG_DATA_UUID, NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::NOTIFY);
    for (auto ch : {setupRx, setupTx, control, dataChannel}) ch->setCallbacks(&events);
    auto dis = server->createService("180a");
    dis->createCharacteristic("2a29", NIMBLE_PROPERTY::READ)->setValue("Seeed Studio");
    dis->createCharacteristic("2a24", NIMBLE_PROPERTY::READ)->setValue("XIAO ESP32-S3 Sense");
    dis->createCharacteristic("2a26", NIMBLE_PROPERTY::READ)->setValue("1");
    auto bas = server->createService("180f");
    uint8_t level = 100; // USB development board, no battery gauge.
    bas->createCharacteristic("2a19", NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY)->setValue(&level, 1);
    auto nus = server->createService(MG_NUS_SERVICE_UUID);
    nus->createCharacteristic(MG_NUS_RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
    nus->createCharacteristic(MG_NUS_TX_UUID, NIMBLE_PROPERTY::NOTIFY);
    for (auto svc : {setup, gadget, dis, bas, nus}) svc->start();
    if (xTaskCreate(serviceTask, "muse", 8192, nullptr, 2, nullptr) != pdPASS) return;
    serviceRunning = true;
    report(paired() ? "Open Muse on phone" : *sdkToken ? "Pair in Muse" : "SDK token needed");
}

const char *museStatus() { return feedback.load(); }
bool museReadyForTask()
{
    if (!mutex || !credentials) return false;
    Lock lock;
    return paired() && subscribedControl && subscribedData && museChat::prepareForTask();
}
bool sendCalendarRequest(const char *message, const char *key)
{
    if (!mutex || !credentials) return false;
    Lock lock;
    if (!paired() || !subscribedControl || !subscribedData || !museChat::readyForTask()) return false;
    const char *status = museChat::ask(message, key);
    if (!museChat::requestId) return false;
    report(status);
    return true;
}
CalendarResult takeCalendarResult()
{
    if (!mutex) return CalendarResult::Waiting;
    Lock lock;
    auto result = museChat::calendarResult;
    museChat::calendarResult = CalendarResult::Waiting;
    return result;
}
char *takeMuseReply()
{
    if (!serviceRunning) return nullptr;
    Lock lock;
    return museChat::takeAnswer();
}

uint32_t musePairPrompt() { return prompt.load(); }
bool musePairPromptVisible(uint32_t id) { return id && displayedPrompt.load() == id; }
void musePairPromptDisplayed(uint32_t id) { displayedPrompt = id; }
void museConfirmPairing(uint32_t id) { confirmedPrompt = id; }
const char *sendToMuse(const char *text)
{
    if (!mutex || !credentials || !museChat::work || !serviceRunning) return "Muse unavailable";
    Lock lock;
    const char *message = museChat::submit(text, paired() && subscribedControl && subscribedData);
    report(message);
    return message;
}
#endif
