// MAP: portable task companion for the XIAO ESP32-S3 Sense.
// Direct Wi-Fi backend sync with persisted offline task edits.

#include <Arduino.h>
#include <SPI.h>
#include <Preferences.h>
#include <new>
#include <sys/time.h>
#include "sync_clock.h"
#ifdef MAP_MUSE
#include "muse_bridge.h"
bool showingMuseRequest = false;
#endif
#ifdef MAP_STT
#include <stt_engine.h>
#include "transcript_review.h"
#endif
#ifndef MAP_NO_DISPLAY
#include <GxEPD2_BW.h>
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSansBold9pt7b.h>
#endif
#if ESP_ARDUINO_VERSION_MAJOR >= 3
#include <ESP_I2S.h>
#else
#include <driver/i2s.h>
#endif

// ================= PINS =================
// Pin numbers and wiring-safety flags live in config.h (shared with the circuit).
#include "config.h"
#ifndef MAP_NO_DISPLAY
#include "ui_icons.h"
#endif

constexpr int PIN_EPD_CS = DISPLAY_CS_PIN;
constexpr int PIN_EPD_DC = DISPLAY_DC_PIN;
constexpr int PIN_EPD_RST = DISPLAY_RESET_PIN;
constexpr int PIN_EPD_BUSY = DISPLAY_BUSY_PIN;
constexpr int PIN_SPI_SCK = DISPLAY_CLOCK_PIN;
constexpr int PIN_SPI_MOSI = DISPLAY_DATA_PIN;

constexpr int PIN_BTN_MENU = MENU_PIN;
constexpr int PIN_BTN_REC = REC_PIN;       // pull tail / push-to-talk
constexpr int PIN_BTN_ACTION = ACTION_PIN;

constexpr int PIN_BUZZER = PIEZO_PIN;
constexpr int PIN_HAPTIC = MOTOR_PIN;      // to the motor driver transistor

constexpr int PIN_MIC_CLK = MIC_CLOCK_PIN; // onboard PDM mic (Sense board)
constexpr int PIN_MIC_DATA = MIC_DATA_PIN;

#ifdef MAP_REAL_154
constexpr bool COMPACT_UI = false;
#else
constexpr bool COMPACT_UI = true;
#endif
#ifndef MAP_NO_DISPLAY
// ================= DISPLAY =================

#ifdef MAP_REAL_154
using EpdPanel = GxEPD2_154_D67;     // Waveshare 1.54" V2, 200x200
constexpr uint8_t EPD_ROTATION = 1;  // 90 degrees clockwise on the physical 200x200 panel
#else
using EpdPanel = GxEPD2_290_T94_V2;  // Tinkered's 2.9" V2, 296x128
constexpr uint8_t EPD_ROTATION = 1;  // landscape
#endif

GxEPD2_BW<EpdPanel, EpdPanel::HEIGHT> display(
    EpdPanel(PIN_EPD_CS, PIN_EPD_DC, PIN_EPD_RST, PIN_EPD_BUSY));

constexpr int16_t UI_SIZE = 200;
constexpr int16_t MOCK_SIZE = 128;
GFXcanvas1 screenCanvas(UI_SIZE, UI_SIZE);
#ifndef MAP_REAL_154
GFXcanvas1 mockCanvas(MOCK_SIZE, MOCK_SIZE);
#endif

#endif

// ================= APP STATE =================

enum class Mood { Idle, Happy, Listen, Think, Sleep, Love, Alert };
enum class Screen { Home, Tasks, Timers, Listening };

Mood mood = Mood::Idle;
uint32_t reactionEndsMs = 0;
Screen screen = Screen::Home;
Screen screenBeforeListening = Screen::Home;
char toast[48] = "Hold REC to record";
int batteryPercent = -1;

bool dirty = true;
bool countdownDirty = false;
bool idleFace = false;
bool firstDraw = true;
bool invertedDisplay = false;

#ifdef MAP_STT
TranscriptReview transcript;
constexpr size_t REVIEW_COLUMNS = COMPACT_UI ? 18 : 14;
constexpr size_t REVIEW_ROWS = 5;

size_t nextTranscriptPage()
{
    size_t offset = transcript.offset, length;
    for (size_t row = 0; row < REVIEW_ROWS && transcript.text[offset]; ++row)
        offset += transcriptLine(transcript.text + offset, REVIEW_COLUMNS, length);
    return offset;
}

void refreshTranscript()
{
    idleFace = false;
    firstDraw = dirty = true;
}
#endif

void toggleDisplayPolarity()
{
    invertedDisplay = !invertedDisplay;
    Preferences settings;
    if (settings.begin("map-display", false)) {
        settings.putBool("inverted", invertedDisplay);
        settings.end();
    }
    firstDraw = true;
    dirty = true;
}

uint8_t partialCount = 0;
uint32_t lastDrawMs = 0;
uint32_t lastInteractionMs = 0;

constexpr uint32_t MIN_REDRAW_MS = 700;      // e-paper: don't refresh faster
constexpr uint8_t FULL_REFRESH_EVERY = 8;   // clears ghosting
constexpr uint32_t SLEEP_AFTER_MS = COMPACT_UI ? 15000 : 60000;

void setToast(const char *text)
{
    strlcpy(toast, text, sizeof(toast));
    dirty = true;
}

void setMood(Mood m)
{
    if (mood != m) { mood = m; dirty = true; }
}

void react(Mood expression)
{
    setMood(expression);
    reactionEndsMs = millis() + 3200;
}

void setScreen(Screen s)
{
    if (screen != s) { screen = s; dirty = true; }
}

void enterIdle()
{
    idleFace = true;
    reactionEndsMs = 0;
    setMood(Mood::Sleep);
    dirty = true;
}

// ================= TASKS =================

#include "task_store.h"
#ifdef MAP_MUSE
void requestFullRefresh() { firstDraw = dirty = true; }
#include "calendar_tasks.h"
#endif

// ================= TIMERS =================

struct AppTimer {
    bool active;
    bool paused;
    uint32_t id;
    uint32_t endMs;
    uint32_t remainingMs;
    uint32_t durationMs;
};
constexpr int MAX_TIMERS = 8;
AppTimer timers[MAX_TIMERS];
uint32_t nextTimerId = 1;
uint32_t selectedTimerId = 0;

AppTimer *findTimer(uint32_t id)
{
    for (auto &timer : timers) {
        if (timer.active && timer.id == id) return &timer;
    }
    return nullptr;
}

int timerCount()
{
    int count = 0;
    for (auto &timer : timers) if (timer.active) ++count;
    return count;
}

AppTimer *timerAt(int index)
{
    for (auto &timer : timers) if (timer.active && index-- == 0) return &timer;
    return nullptr;
}

int selectedTimerIndex()
{
    int index = 0;
    for (auto &timer : timers) {
        if (!timer.active) continue;
        if (timer.id == selectedTimerId) break;
        ++index;
    }
    return index;
}

// Same syntax as the ESP-IDF firmware: 5m, 30s, 5m30s, max 60 minutes.
bool parseDuration(const char *text, uint32_t *seconds)
{
    uint32_t total = 0;
    bool seenM = false, seenS = false;
    if (!*text) return false;
    while (*text) {
        if (!isdigit((unsigned char)*text)) return false;
        uint32_t value = 0;
        while (isdigit((unsigned char)*text)) {
            value = value * 10 + (*text++ - '0');
            if (value > 3600) return false;
        }
        if (*text == 'm' && !seenM && !seenS) { total += value * 60; seenM = true; }
        else if (*text == 's' && !seenS) { total += value; seenS = true; }
        else return false;
        text++;
    }
    if (total < 1 || total > 3600) return false;
    *seconds = total;
    return true;
}

void startTimer(uint32_t seconds)
{
    for (auto &t : timers) {
        if (!t.active) {
            uint32_t durationMs = seconds * 1000UL;
            t = {true, false, nextTimerId++, millis() + durationMs, 0, durationMs};
            selectedTimerId = t.id;
            Serial.printf("Timer #%lu started: %lu:%02lu\n", (unsigned long)t.id,
                          (unsigned long)(seconds / 60), (unsigned long)(seconds % 60));
            char msg[32];
            snprintf(msg, sizeof(msg), "Timer %lum%02lus set", (unsigned long)(seconds / 60),
                     (unsigned long)(seconds % 60));
            setToast(msg);
            if (screen != Screen::Listening) setScreen(Screen::Timers);
            return;
        }
    }
    setToast("No free timers");
}

int32_t timerRemainingMs(const AppTimer &t)
{
    return t.paused ? int32_t(t.remainingMs) : int32_t(t.endMs - millis());
}

AppTimer *soonestTimer()
{
    AppTimer *best = nullptr;
    for (auto &t : timers) {
        if (t.active && !t.paused && (!best || timerRemainingMs(t) < timerRemainingMs(*best))) best = &t;
    }
    return best;
}

void removeTimer(AppTimer &timer)
{
    timer.active = false;
    if (selectedTimerId == timer.id) {
        const AppTimer *next = timerAt(0);
        selectedTimerId = next ? next->id : 0;
    }
}

void cancelTimer(uint32_t id)
{
    AppTimer *timer = findTimer(id);
    if (!timer) {
        Serial.println("No active timer with that ID.");
        return;
    }
    removeTimer(*timer);
    Serial.printf("Timer #%lu cancelled.\n", (unsigned long)id);
    setToast("Timer cancelled");
}

void setTimerPaused(uint32_t id, bool paused)
{
    AppTimer *timer = findTimer(id);
    if (!timer || (!timer->paused && timerRemainingMs(*timer) <= 0)) {
        Serial.println("No active timer with that ID.");
        return;
    }
    if (timer->paused != paused) {
        uint32_t now = millis();
        if (paused) {
            int32_t remaining = int32_t(timer->endMs - now);
            if (remaining <= 0) return;
            timer->remainingMs = remaining;
        } else {
            timer->endMs = now + timer->remainingMs;
        }
        timer->paused = paused;
    }
    Serial.printf("Timer #%lu %s.\n", (unsigned long)id, paused ? "paused" : "running");
    setToast(paused ? "Timer paused" : "Timer running");
    react(paused ? Mood::Sleep : Mood::Think);
}

void printTimers()
{
    Serial.println("--- ACTIVE TIMERS ---");
    bool any = false;
    for (auto &t : timers) {
        if (!t.active) continue;
        int32_t s = max<int32_t>(0, (timerRemainingMs(t) + 999) / 1000);
        Serial.printf("#%lu - %ld:%02ld%s\n", (unsigned long)t.id, (long)(s / 60),
                      (long)(s % 60), t.paused ? " (paused)" : "");
        any = true;
    }
    if (!any) Serial.println("No timers running.");
}

void formatRemaining(const AppTimer &t, char *out, size_t size)
{
    int32_t s = max<int32_t>(0, (timerRemainingMs(t) + 999) / 1000);
    snprintf(out, size, "%02ld:%02ld", (long)(s / 60), (long)(s % 60));
}

// ================= SOUND + HAPTIC =================

struct Note { uint16_t freq, ms; };
const Note SND_CLICK[] = {{2200, 25}};
const Note SND_CHIRP[] = {{1800, 60}, {0, 30}, {2400, 80}};
const Note SND_REC_START[] = {{1800, 65}};
const Note SND_ERROR[] = {{400, 180}};
const Note SND_ALARM[] = {{2000, 150}, {0, 100}, {2000, 150}, {0, 100}, {2000, 150}, {0, 300},
                          {2000, 150}, {0, 100}, {2000, 150}, {0, 100}, {2000, 150}};

// Sound and haptic run on their own task, so a slow e-paper refresh (0.6-3 s)
// can't stretch or swallow beeps. Other code just posts requests to the queue.
struct FxRequest { const Note *melody; uint8_t len; uint16_t hapticMs; };
QueueHandle_t fxQueue = nullptr;

void postFx(const Note *m, uint8_t len, uint16_t hapticMs)
{
    FxRequest r = {m, len, hapticMs};
    if (fxQueue) xQueueSend(fxQueue, &r, 0);
}

volatile bool muted = false;   // toggled with the `mute` serial command

// Stop the tone AND park the pin LOW. After noTone() the pin can be left HIGH,
// which a simulated piezo may treat as a constant beep.
void silence()
{
    noTone(PIN_BUZZER);
    pinMode(PIN_BUZZER, OUTPUT);
    digitalWrite(PIN_BUZZER, LOW);
}

template <size_t N> void play(const Note (&m)[N])
{
    if (piezoWiringVerified && !muted) postFx(m, N, 0);   // see config.h
}

void buzz(uint16_t ms)
{
    if (motorWiringVerified) postFx(nullptr, 0, ms);  // see config.h
}

void fxTask(void *)
{
    const Note *melody = nullptr;
    uint8_t len = 0, pos = 0;
    uint32_t noteEndMs = 0, hapticEndMs = 0;
    bool hapticOn = false;
    FxRequest r;
    for (;;) {
        if (xQueueReceive(fxQueue, &r, pdMS_TO_TICKS(2)) == pdTRUE) {
            if (r.melody) { melody = r.melody; len = r.len; pos = 0; noteEndMs = millis(); }
            if (r.hapticMs) {
                digitalWrite(PIN_HAPTIC, HIGH);
                hapticOn = true;
                hapticEndMs = millis() + r.hapticMs;
            }
        }
        uint32_t now = millis();
        if (melody && muted) {
            silence();
            melody = nullptr;
        }
        if (melody && (int32_t)(now - noteEndMs) >= 0) {
            if (pos >= len) {
                silence();
                melody = nullptr;
            } else {
                const Note &n = melody[pos++];
                // Pass the duration too, so each note stops by itself even if noTone() is ignored.
                if (n.freq) tone(PIN_BUZZER, n.freq, n.ms);
                else silence();
                noteEndMs = now + n.ms;
            }
        }
        if (hapticOn && (int32_t)(now - hapticEndMs) >= 0) {
            digitalWrite(PIN_HAPTIC, LOW);
            hapticOn = false;
        }
    }
}

// ================= MICROPHONE =================
// Read on its own task so blocking e-paper refreshes don't drop audio.

constexpr uint32_t SAMPLE_RATE = 16000;
// Keep the first 8 seconds while REC is held; release starts recognition.
int16_t *recBuffer = nullptr;
size_t recMaxSamples = 0;

void allocRecBuffer()
{
    if (psramFound()) {
        recBuffer = static_cast<int16_t *>(ps_malloc(SAMPLE_RATE * 8 * sizeof(int16_t)));
        if (recBuffer) recMaxSamples = SAMPLE_RATE * 8;
    }
    if (!recBuffer) {
        recBuffer = static_cast<int16_t *>(malloc(SAMPLE_RATE * 3 * sizeof(int16_t)));
        if (recBuffer) recMaxSamples = SAMPLE_RATE * 3;
    }
}
portMUX_TYPE recordingLock = portMUX_INITIALIZER_UNLOCKED;
size_t recCount = 0;
bool recording = false;
bool recReserved = false; // Protected by recordingLock until transcription is collected.
uint8_t micLevel = 0;   // 0-100
bool micOk = false;

#ifdef MAP_STT
bool wakeCapturing = false;
#include "wake_audio.h"
#endif

#if ESP_ARDUINO_VERSION_MAJOR >= 3
I2SClass mic;
bool micBegin()
{
    mic.setPinsPdmRx(PIN_MIC_CLK, PIN_MIC_DATA);
    return mic.begin(I2S_MODE_PDM_RX, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
}
size_t micRead(int16_t *buf, size_t n) { return mic.readBytes((char *)buf, n * 2) / 2; }
#else
bool micBegin()
{
    i2s_config_t config = {};
    config.mode = i2s_mode_t(I2S_MODE_MASTER | I2S_MODE_RX | I2S_MODE_PDM);
    config.sample_rate = SAMPLE_RATE;
    config.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    config.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
    config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL2;
    config.dma_buf_count = 8;
    config.dma_buf_len = 128;
    i2s_pin_config_t pins = {};
    pins.mck_io_num = pins.bck_io_num = pins.data_out_num = I2S_PIN_NO_CHANGE;
    pins.ws_io_num = PIN_MIC_CLK;
    pins.data_in_num = PIN_MIC_DATA;
    if (i2s_driver_install(I2S_NUM_0, &config, 0, nullptr) != ESP_OK) return false;
    if (i2s_set_clk(I2S_NUM_0, SAMPLE_RATE, I2S_BITS_PER_SAMPLE_16BIT, I2S_CHANNEL_MONO) == ESP_OK &&
        i2s_set_pin(I2S_NUM_0, &pins) == ESP_OK) return true;
    i2s_driver_uninstall(I2S_NUM_0);
    return false;
}
size_t micRead(int16_t *buf, size_t n)
{
    size_t got = 0;
    i2s_read(I2S_NUM_0, buf, n * 2, &got, portMAX_DELAY);
    return got / 2;
}
#endif

void audioTask(void *)
{
    static int16_t chunk[256];
    for (;;) {
        size_t n = micRead(chunk, 256);
        if (n == 0) { vTaskDelay(1); continue; }
#ifdef MAP_STT
        rememberWakeAudio(chunk, n);
#endif

        int64_t sum = 0;
        for (size_t i = 0; i < n; i++) sum += (int32_t)chunk[i] * chunk[i];
        float rms = sqrtf((float)sum / n);
        uint8_t level = (uint8_t)constrain(rms / 60.0f, 0.0f, 100.0f);
        portENTER_CRITICAL(&recordingLock);
        micLevel = level;
        if (recording) {
            size_t space = recMaxSamples - recCount;
            size_t k = n < space ? n : space;
            memcpy(recBuffer + recCount, chunk, k * sizeof(int16_t));
            recCount += k;
        }
        portEXIT_CRITICAL(&recordingLock);
    }
}

// ================= 200 x 200 E-PAPER UI =================

#ifndef MAP_NO_DISPLAY

constexpr uint16_t INK = 0;
constexpr uint16_t PAPER = 1;
constexpr int16_t CONTENT_LEFT = 12;
constexpr int16_t CONTENT_WIDTH = UI_SIZE - 2 * CONTENT_LEFT;
constexpr int TASK_GLYPH_BASE = 5;
GFXcanvas1 taskGlyphs(UI_SIZE, 20);

void fitText(char *out, size_t size, const char *text, int maxChars)
{
    size_t length = strlen(text);
    size_t count = min(length, min(size - 1, size_t(maxChars)));
    memcpy(out, text, count);
    if (count < length && count >= 3) memcpy(out + count - 3, "...", 3);
    out[count] = '\0';
}

void renderTaskText(GFXcanvas1 &canvas, int16_t x, int16_t baseline, const char *text,
                    uint16_t color, int widthScale, bool struck)
{
    constexpr int heightScale = 4;
    taskGlyphs.fillScreen(INK);
    taskGlyphs.setFont(&FreeSans9pt7b);
    taskGlyphs.setTextSize(1);
    taskGlyphs.setTextWrap(false);
    taskGlyphs.setTextColor(PAPER);
    taskGlyphs.setCursor(1, 14);
    taskGlyphs.print(text);
    int width = taskGlyphs.getCursorX() * widthScale / TASK_GLYPH_BASE;
    int y = baseline - 14 * heightScale / TASK_GLYPH_BASE;
    for (int row = 0; row < 20 * heightScale / TASK_GLYPH_BASE; ++row) {
        for (int col = 0; col < width; ++col) {
            for (int sy = row * TASK_GLYPH_BASE / heightScale;
                 sy < (row + 1) * TASK_GLYPH_BASE / heightScale; ++sy) {
                for (int sx = col * TASK_GLYPH_BASE / widthScale;
                     sx < (col + 1) * TASK_GLYPH_BASE / widthScale; ++sx) {
                    if (taskGlyphs.getPixel(sx, sy)) canvas.drawPixel(x + col, y + row, color);
                }
            }
        }
    }
    if (struck) canvas.fillRect(x, baseline - 6, width, 2, color);
}

#ifndef MAP_REAL_154
struct MockLabel {
    int16_t x, y;
    uint16_t color;
    uint8_t scale;
    bool taskText;
    bool struck;
    char text[48];
};
MockLabel mockLabels[16];
size_t mockLabelCount = 0;
struct MockBitmap { int16_t x, y; const UiBitmap *asset; };
MockBitmap mockBitmaps[4];
size_t mockBitmapCount = 0;
#endif

void uiText(int16_t x, int16_t y, const char *text, uint8_t scale = 1,
            uint16_t color = PAPER, bool taskText = false, bool struck = false)
{
#ifndef MAP_REAL_154
    // Rasterize text at panel resolution so downsampling can't erase its strokes.
    if (mockLabelCount < sizeof(mockLabels) / sizeof(mockLabels[0])) {
        MockLabel &label = mockLabels[mockLabelCount++];
        label.x = x * MOCK_SIZE / UI_SIZE;
        label.y = y * MOCK_SIZE / UI_SIZE;
        label.color = color;
        label.scale = scale;
        label.taskText = taskText;
        label.struck = struck;
        if (taskText) strlcpy(label.text, text, sizeof(label.text));
        else fitText(label.text, sizeof(label.text), text, (MOCK_SIZE - 7 - label.x) / (6 * scale));
    }
#else
    if (taskText) {
        renderTaskText(screenCanvas, x, y, text, color, scale, struck);
        return;
    }
    screenCanvas.setFont(nullptr);
    screenCanvas.setTextSize(scale);
    screenCanvas.setTextColor(color);
    screenCanvas.setCursor(x, y);
    screenCanvas.print(text);
#endif
}

void uiHeading(int16_t x, int16_t baseline, const char *text)
{
    screenCanvas.setTextSize(1);
    screenCanvas.setFont(&FreeSansBold9pt7b);
    screenCanvas.setTextColor(PAPER);
    screenCanvas.setCursor(x, baseline);
    screenCanvas.print(text);
}

void centeredText(int16_t y, const char *text, uint8_t scale = 1)
{
    int16_t w = strlen(text) * 6 * scale;
    if (COMPACT_UI) w = w * UI_SIZE / MOCK_SIZE;
    uiText((UI_SIZE - w) / 2, y, text, scale);
}

void uiOutline(int16_t x, int16_t y, int16_t w, int16_t h, int16_t radius,
               uint16_t color = PAPER)
{
    screenCanvas.drawRoundRect(x, y, w, h, radius, color);
    if (COMPACT_UI) {
        screenCanvas.drawRoundRect(x + 1, y + 1, w - 2, h - 2, max<int16_t>(0, radius - 1), color);
    }
}

void drawExpression(int16_t x, int16_t y, int16_t scale)
{
    for (int16_t eye : {int16_t(x + 13 * scale), int16_t(x + 31 * scale)}) {
        switch (mood) {
        case Mood::Happy:
        case Mood::Love:
            for (int16_t offset = 0; offset < 2 * scale; ++offset) {
                int16_t top = y + 9 * scale + offset;
                screenCanvas.drawLine(eye - 5 * scale, top + 5 * scale, eye, top, PAPER);
                screenCanvas.drawLine(eye, top, eye + 5 * scale, top + 5 * scale, PAPER);
            }
            break;
        case Mood::Sleep:
            screenCanvas.fillRoundRect(eye - 5 * scale, y + 13 * scale, 10 * scale,
                                       3 * scale, scale, PAPER);
            break;
        case Mood::Think:
            screenCanvas.fillRoundRect(eye - 4 * scale, y + 12 * scale, 8 * scale,
                                       8 * scale, 3 * scale, PAPER);
            screenCanvas.fillRect(eye - 5 * scale, y + 11 * scale, 11 * scale, scale, PAPER);
            break;
        case Mood::Alert:
            screenCanvas.drawCircle(eye, y + 13 * scale, 4 * scale, PAPER);
            screenCanvas.fillCircle(eye, y + 13 * scale, scale, PAPER);
            break;
        case Mood::Listen:
            screenCanvas.fillRoundRect(eye - 3 * scale, y + 6 * scale, 6 * scale,
                                       13 * scale, 3 * scale, PAPER);
            break;
        case Mood::Idle:
            screenCanvas.fillRoundRect(eye - 3 * scale, y + 8 * scale, 6 * scale,
                                       10 * scale, 3 * scale, PAPER);
            break;
        }
    }
}

void drawHeader(const char *title, bool showCornerFace = true)
{
    if (showCornerFace) {
        uiOutline(CONTENT_LEFT, 8, 44, 26, 9);
        drawExpression(CONTENT_LEFT, 8, 1);
    }
    uiHeading(showCornerFace ? 64 : CONTENT_LEFT, 27, title);
    uiOutline(162, 15, 23, 12, 2);
    screenCanvas.fillRect(185, 18, 2, 6, PAPER);
    if (batteryPercent < 0) {
        uiText(171, COMPACT_UI ? 15 : 17, "?");
    } else {
        int16_t fill = (batteryPercent * 17 + 50) / 100;
        if (fill > 0) screenCanvas.fillRect(165, 18, fill, 6, PAPER);
    }
    screenCanvas.drawFastHLine(CONTENT_LEFT, 40, CONTENT_WIDTH, PAPER);
}

enum class ControlIcon { Menu, Rec, Action };
constexpr int16_t ACTION_ICON_X = UI_SIZE - 27;

void drawAsset(const UiBitmap &asset, int16_t x, int16_t y)
{
#ifdef MAP_REAL_154
    screenCanvas.drawBitmap(x - asset.size / 2, y - asset.size / 2, asset.pixels,
                            asset.size, asset.size, PAPER);
#else
    // Paint at the simulator's native resolution to keep both halves symmetric.
    if (mockBitmapCount < sizeof(mockBitmaps) / sizeof(mockBitmaps[0])) {
        mockBitmaps[mockBitmapCount++] = {
            int16_t(x * MOCK_SIZE / UI_SIZE - asset.size / 2),
            int16_t(y * MOCK_SIZE / UI_SIZE - asset.size / 2), &asset
        };
    }
#endif
}

void drawControlIcon(ControlIcon icon, int16_t x, int16_t y)
{
    static const UiBitmap *const bitmaps[] = {&ICON_MENU, &ICON_REC, &ICON_ACTION};
    drawAsset(*bitmaps[static_cast<unsigned>(icon)], x, y);
}

void drawFooter(ControlIcon control, const char *first, const char *second)
{
    bool actionOnRight = control == ControlIcon::Action;
    int16_t textX = actionOnRight ? CONTENT_LEFT : 43;
    screenCanvas.drawFastHLine(CONTENT_LEFT, 160, CONTENT_WIDTH, PAPER);
    drawControlIcon(control, actionOnRight ? ACTION_ICON_X : 21, 174);
    uiText(textX, 165, first);
    if (*second) uiText(textX, 178, second);
}

void drawHome()
{
    drawHeader("", false);
    drawAsset(ICON_WORDMARK, 42, 22);
    if (const AppTimer *timer = soonestTimer()) {
        drawExpression(34, 76, 3);
        char remaining[8];
        formatRemaining(*timer, remaining, sizeof(remaining));
        centeredText(54, remaining, COMPACT_UI ? 1 : 2);
    } else {
        drawExpression(12, 48, 4);
    }
    drawControlIcon(ControlIcon::Menu, 27, 174);
    drawControlIcon(ControlIcon::Rec, 100, 174);
    drawControlIcon(ControlIcon::Action, ACTION_ICON_X, 174);
}

constexpr int16_t TASK_TEXT_X = CONTENT_LEFT + 6;
constexpr int16_t TASK_TOP = 47;
constexpr int16_t TASK_BOTTOM = 157;
constexpr int16_t TASK_LINE_PITCH = 20;
constexpr int16_t TASK_GAP = 3;

struct TaskLayout {
    struct Line { const char *start; uint8_t length; };
    Line lines[5];
    uint8_t count;
    uint8_t scale;
    bool complete;
};

TaskLayout wrapTask(const char *text, uint8_t scale, bool atWords)
{
    constexpr int logicalWidth = UI_SIZE - 2 * TASK_TEXT_X;
    constexpr int width = COMPACT_UI ? logicalWidth * MOCK_SIZE / UI_SIZE : logicalWidth;
    TaskLayout result{};
    result.scale = scale;
    while (*text && result.count < sizeof(result.lines) / sizeof(result.lines[0])) {
        const char *end = text;
        const char *lastSpace = nullptr;
        int pixels = 1;
        while (*end) {
            uint8_t c = static_cast<uint8_t>(*end);
            int advance = c >= 32 && c <= 126 ? pgm_read_byte(&FreeSans9pt7bGlyphs[c - 32].xAdvance) : 0;
            if ((pixels + advance) * scale / TASK_GLYPH_BASE > width) break;
            if (c == ' ') lastSpace = end;
            pixels += advance;
            ++end;
        }
        if (*end && *end != ' ' && atWords && lastSpace && lastSpace > text) end = lastSpace;
        const char *trimmed = end;
        while (trimmed > text && trimmed[-1] == ' ') --trimmed;
        result.lines[result.count++] = {text, uint8_t(trimmed - text)};
        text = end;
        while (*text == ' ') ++text;
    }
    result.complete = *text == '\0';
    return result;
}

constexpr size_t TASK_LABEL_SIZE = sizeof(Task::text) + sizeof(Task::serverId) + 12;

TaskLayout taskLayout(const Task &task, char *label)
{
    if (task.calendar != CalendarDelivery::None) strlcpy(label, task.text, TASK_LABEL_SIZE);
    else if (task.serverId[0]) snprintf(label, TASK_LABEL_SIZE, "#%s %s", task.serverId, task.text);
    else snprintf(label, TASK_LABEL_SIZE, "[sync] %s", task.text);
    TaskLayout layout = wrapTask(label, 4, true);
    return layout.complete ? layout : wrapTask(label, 3, false);
}

int16_t taskCardHeight(const TaskLayout &layout)
{
    return max(33, 6 + TASK_LINE_PITCH * layout.count);
}

void drawTasks()
{
    drawHeader("Tasks");
    int count = taskCount();
    if (!count) {
        uiText(CONTENT_LEFT + 6, 68, COMPACT_UI ? "No tasks" : "No tasks yet", 2);
        drawFooter(ControlIcon::Menu, "Switch screen", toast);
        return;
    }

    constexpr int visibleRows = 3;
    const Task *selectedTask = taskAt(taskCursor);
    char selectedLabel[TASK_LABEL_SIZE];
    TaskLayout selectedLayout = taskLayout(*selectedTask, selectedLabel);
    int first = taskCursor;
    int usedHeight = taskCardHeight(selectedLayout);
    while (first > 0 && taskCursor - first < visibleRows - 1) {
        char previousLabel[TASK_LABEL_SIZE];
        int previousHeight = taskCardHeight(taskLayout(*taskAt(first - 1), previousLabel));
        if (usedHeight + TASK_GAP + previousHeight > TASK_BOTTOM - TASK_TOP) break;
        usedHeight += TASK_GAP + previousHeight;
        --first;
    }

    int16_t y = TASK_TOP;
    for (int index = first; index < count && index < first + visibleRows; ++index) {
        const Task *task = taskAt(index);
        bool selected = index == taskCursor;
        char label[TASK_LABEL_SIZE];
        TaskLayout layout = selected ? selectedLayout : taskLayout(*task, label);
        int16_t height = taskCardHeight(layout);
        if (y + height > TASK_BOTTOM) break;
        if (selected) screenCanvas.fillRoundRect(CONTENT_LEFT, y, CONTENT_WIDTH, height, 6, PAPER);
        else uiOutline(CONTENT_LEFT, y, CONTENT_WIDTH, height, 6);
        int16_t baseline = y + (height - (layout.count - 1) * TASK_LINE_PITCH) / 2 + 5;
        for (uint8_t i = 0; i < layout.count; ++i) {
            char line[sizeof(task->text)];
            memcpy(line, layout.lines[i].start, layout.lines[i].length);
            line[layout.lines[i].length] = '\0';
            uiText(TASK_TEXT_X, baseline, line, layout.scale, selected ? INK : PAPER,
                   true, task->checked);
            baseline += TASK_LINE_PITCH;
        }
        y += height + TASK_GAP;
    }
    char hint[44];
    snprintf(hint, sizeof(hint), "Tap: Move %d/%d", taskCursor + 1, count);
    const char *detail = selectedTask->checked ? "Hold: Undo" : "Hold: Mark done";
#ifdef MAP_MUSE
    if (selectedTask->calendar != CalendarDelivery::None) detail = calendarStatus(*selectedTask);
#endif
    drawFooter(ControlIcon::Action, hint, detail);
}


void drawFocusRing(const AppTimer &timer)
{
    constexpr int16_t centerX = 100, centerY = 75, radius = 32;
    screenCanvas.drawCircle(centerX, centerY, radius, PAPER);
    int32_t remaining = max<int32_t>(0, timerRemainingMs(timer));
    constexpr int segments = 80;
    int occupied = min(segments, int((uint32_t(remaining) * segments + timer.durationMs - 1) /
                                     timer.durationMs));
    for (int index = 0; index < occupied; ++index) {
        float angle = index * (2.0f * PI / segments);
        screenCanvas.fillCircle(centerX + lroundf(sinf(angle) * radius),
                                centerY - lroundf(cosf(angle) * radius), 2, PAPER);
    }
    char label[8];
    formatRemaining(timer, label, sizeof(label));
    int16_t x, y;
    uint16_t w, h;
    screenCanvas.setFont(&FreeSansBold9pt7b);
    screenCanvas.setTextSize(1);
    screenCanvas.getTextBounds(label, 0, 0, &x, &y, &w, &h);
    if (COMPACT_UI) {
        uiText(77, centerY - 13, label);
        uiText(timer.paused ? 77 : 86, centerY + 8, timer.paused ? "PAUSE" : "RUN");
    } else {
        uiHeading(centerX - int16_t(w) / 2 - x, centerY + 6, label);
        uiText(timer.paused ? 82 : 79, centerY + 11, timer.paused ? "PAUSED" : "RUNNING");
    }
}

void drawTimers()
{
    drawHeader("Timers");
    const AppTimer *selected = findTimer(selectedTimerId);
    if (selected) {
        drawFocusRing(*selected);
    } else {
        screenCanvas.drawCircle(100, 75, 32, PAPER);
        centeredText(67, "05:00", COMPACT_UI ? 1 : 2);
    }

    int count = timerCount();
    constexpr int visibleRows = 3;
    int selectedRow = selectedTimerIndex();
    int first = max(0, selectedRow - visibleRows + 1);
    for (int index = first; index <= count && index < first + visibleRows; ++index) {
        int16_t y = 110 + (index - first) * 17;
        bool selectedOption = index == selectedRow;
        if (selectedOption) screenCanvas.fillRoundRect(CONTENT_LEFT, y, CONTENT_WIDTH, 15, 4, PAPER);
        uint16_t color = selectedOption ? INK : PAPER;
        if (const AppTimer *timer = timerAt(index)) {
            char label[8], name[24];
            formatRemaining(*timer, label, sizeof(label));
            snprintf(name, sizeof(name), "#%lu  %s", (unsigned long)timer->id,
                     timer->paused ? "Paused" : "Running");
            uiText(18, y + 4, name, 1, color);
            uiText(COMPACT_UI ? 140 : 150, y + 4, label, 1, color);
        } else {
            uiText(18, y + 4, "+ Add timer", 1, color);
        }
    }
    char hint[44];
    snprintf(hint, sizeof(hint), "Tap: Move %d/%d",
             selectedRow + 1, count + 1);
    const char *action = selected ? (selected->paused ? "Resume" : "Pause") : "Start";
    char hold[32];
    snprintf(hold, sizeof(hold), "Hold: %s", action);
    if (count) drawFooter(ControlIcon::Action, hint, hold);
    else drawFooter(ControlIcon::Action, "Tap: Start", "");
}

// The activity indicator fills the center between the header and footer.
constexpr uint8_t LISTEN_PHASES = 5;
constexpr int16_t LISTEN_BAR_WIDTH = 16, LISTEN_BAR_PITCH = 28;
constexpr int16_t LISTEN_BARS_W = (LISTEN_PHASES - 1) * LISTEN_BAR_PITCH + LISTEN_BAR_WIDTH;
constexpr int16_t LISTEN_BARS_H = 80;
constexpr int16_t LISTEN_BARS_X = (UI_SIZE - LISTEN_BARS_W) / 2;
constexpr int16_t LISTEN_BARS_Y = (UI_SIZE - LISTEN_BARS_H) / 2;
uint8_t listeningPhase = 0;

void drawRecording()
{
    drawHeader("");
    if (micOk) {
        constexpr uint8_t heights[LISTEN_PHASES] = {LISTEN_BARS_H, 56, 28, 28, 56};
        for (uint8_t i = 0; i < LISTEN_PHASES; ++i) {
            int16_t h = heights[(i + LISTEN_PHASES - listeningPhase) % LISTEN_PHASES];
            screenCanvas.fillRoundRect(LISTEN_BARS_X + LISTEN_BAR_PITCH * i,
                                       LISTEN_BARS_Y + (LISTEN_BARS_H - h) / 2,
                                       LISTEN_BAR_WIDTH, h, LISTEN_BAR_WIDTH / 2, PAPER);
        }
    }
#ifdef MAP_STT
    if (wakeCapturing) {
        centeredText(169, "Listening...", 2);
        return;
    }
#endif
    screenCanvas.drawFastHLine(CONTENT_LEFT, 160, CONTENT_WIDTH, PAPER);
    centeredText(168, micOk ? "Release to stop" : "Mic unavailable");
    if (!micOk) centeredText(181, "Release to exit");
}

#ifdef MAP_STT
void drawTranscript()
{
#ifdef MAP_MUSE
    if (transcript.state == ReviewState::MuseReply) drawHeader("Muse reply", false);
    else if (showingMuseRequest && transcript.state == ReviewState::Heard) drawHeader("You asked", false);
    else
#endif
    drawHeader(transcript.state == ReviewState::Heard ? "I heard" : "Speech", false);
    if (transcript.state == ReviewState::Working) {
        uiText(12, 66, "Transcribing...");
        return;
    }
    if (transcript.state != ReviewState::Heard && transcript.state != ReviewState::MuseReply) {
        uiText(12, 66, transcript.state == ReviewState::Empty ? "No speech heard" : "Capture failed");
        drawFooter(ControlIcon::Menu, "Back", "REC: Try again");
        return;
    }
    size_t offset = transcript.offset;
    for (size_t row = 0; row < REVIEW_ROWS && transcript.text[offset]; ++row) {
        size_t length;
        size_t advance = transcriptLine(transcript.text + offset, REVIEW_COLUMNS, length);
        char line[REVIEW_COLUMNS + 1];
        memcpy(line, transcript.text + offset, length);
        line[length] = 0;
        uiText(12, 48 + row * 22, line, COMPACT_UI ? 1 : 2);
        offset += advance;
    }
    const char *hint = "MENU: Back";
#ifdef MAP_MUSE
    if (showingMuseRequest) hint = museStatus();
    else if (transcript.state == ReviewState::Heard && reviewingCalendarId) {
        if (Task *task = taskById(reviewingCalendarId)) hint = calendarStatus(*task);
    }
#endif
    drawFooter(ControlIcon::Action, transcript.text[offset] ? "Tap: Next page" : "Tap: Done", hint);
}
#endif

void drawScreen(uint32_t pairPrompt)
{
#ifndef MAP_REAL_154
    mockLabelCount = 0;
    mockBitmapCount = 0;
#endif
    screenCanvas.fillScreen(PAPER);
    screenCanvas.fillRoundRect(1, 1, UI_SIZE - 2, UI_SIZE - 2, 15, INK);
#ifdef MAP_MUSE
    if (pairPrompt) {
        drawHeader("Pair with Muse", false);
        uiText(12, 72, "Tap ACTION to pair.");
        return;
    }
#endif
    if (idleFace) {
        screenCanvas.fillRoundRect(45, 86, 38, 7, 3, PAPER);
        screenCanvas.fillRoundRect(117, 86, 38, 7, 3, PAPER);
        uiText(124, 67, "z");
        uiText(139, 52, "z");
        uiText(154, 32, "z", 2);
        return;
    }
#ifdef MAP_STT
    if (transcript.state != ReviewState::Hidden && screen != Screen::Listening) {
        drawTranscript();
        return;
    }
#endif
    switch (screen) {
    case Screen::Home: drawHome(); break;
    case Screen::Tasks: drawTasks(); break;
    case Screen::Timers: drawTimers(); break;
    case Screen::Listening: drawRecording(); break;
    }
}

#ifndef MAP_REAL_154
void composeMockFrame()
{
    for (int16_t y = 0; y < MOCK_SIZE; ++y) {
        for (int16_t x = 0; x < MOCK_SIZE; ++x) {
            int16_t sx = (2 * x + 1) * UI_SIZE / (2 * MOCK_SIZE);
            int16_t sy = (2 * y + 1) * UI_SIZE / (2 * MOCK_SIZE);
            mockCanvas.drawPixel(x, y, screenCanvas.getPixel(sx, sy));
        }
    }
    for (size_t i = 0; i < mockBitmapCount; ++i) {
        const MockBitmap &bitmap = mockBitmaps[i];
        mockCanvas.drawBitmap(bitmap.x, bitmap.y, bitmap.asset->pixels,
                              bitmap.asset->size, bitmap.asset->size, PAPER);
    }
    mockCanvas.setTextWrap(false);
    for (size_t i = 0; i < mockLabelCount; ++i) {
        const MockLabel &label = mockLabels[i];
        if (label.taskText) {
            renderTaskText(mockCanvas, label.x, label.y, label.text, label.color, label.scale, label.struck);
            continue;
        }
        mockCanvas.setFont(nullptr);
        mockCanvas.setTextSize(label.scale);
        mockCanvas.setTextColor(label.color);
        mockCanvas.setCursor(label.x, label.y);
        mockCanvas.print(label.text);
    }
}
#endif

void render()
{
    static Screen previousScreen = screen;
    static bool previousIdle = idleFace;
    bool full = firstDraw || partialCount >= FULL_REFRESH_EVERY ||
                previousScreen != screen || previousIdle != idleFace;
#ifdef MAP_REAL_154
    static uint8_t previousFrame[5000] = {};
#endif
    bool countdownOnly = !full && !dirty && countdownDirty;
    uint32_t drawingPairPrompt = 0;
#ifdef MAP_MUSE
    drawingPairPrompt = musePairPrompt();
#endif
    drawScreen(drawingPairPrompt);

#ifdef MAP_REAL_154
    GFXcanvas1 &frame = screenCanvas;
#else
    GFXcanvas1 &frame = mockCanvas;
    composeMockFrame();
#endif

    int16_t size = frame.width();
    int16_t x = (display.width() - size) / 2;
    int16_t y = (display.height() - size) / 2;
    if (full) {
        display.setFullWindow();
        partialCount = 0;
    } else {
        int top = countdownOnly ? 41 * size / UI_SIZE : 0;
        int16_t cutoff = screen == Screen::Home ? 82 : 160;
        int bottom = countdownOnly ? (cutoff * size + UI_SIZE - 1) / UI_SIZE : size;
#ifdef MAP_REAL_154
        int left = size, right = -1;
        top = size; bottom = 0;
        const int stride = (size + 7) / 8;
        for (int row = 0; row < size; ++row) for (int col = 0; col < stride; ++col) {
            int offset = row * stride + col;
            if (frame.getBuffer()[offset] == previousFrame[offset]) continue;
            left = min(left, col * 8); right = max(right, min(int(size), col * 8 + 8));
            top = min(top, row); bottom = max(bottom, row + 1);
        }
        if (right < 0) { dirty = countdownDirty = false; lastDrawMs = millis(); return; }
        display.setPartialWindow(x + left, y + top, right - left, bottom - top);
#else
        display.setPartialWindow(x, y + top, size, bottom - top);
#endif
        ++partialCount;
    }

    display.firstPage();
    do {
        display.fillScreen(invertedDisplay ? GxEPD_BLACK : GxEPD_WHITE);
        display.drawBitmap(x, y, frame.getBuffer(), size, size,
                           invertedDisplay ? GxEPD_BLACK : GxEPD_WHITE,
                           invertedDisplay ? GxEPD_WHITE : GxEPD_BLACK);
    } while (display.nextPage());
#ifdef MAP_MUSE
    musePairPromptDisplayed(drawingPairPrompt);
#endif

#ifdef MAP_REAL_154
    memcpy(previousFrame, frame.getBuffer(), sizeof(previousFrame));
#endif
    if (idleFace) display.hibernate();
    previousScreen = screen;
    previousIdle = idleFace;
    firstDraw = false;
    dirty = false;
    countdownDirty = false;
    lastDrawMs = millis();
}


#else
void render()
{
    dirty = false;
    countdownDirty = false;
    lastDrawMs = millis();
}
#endif

void handleVoice(const char *text);
#ifdef MAP_STT
void wake();
void showMicScreen();
#include "wake_word.h"
#include "speech_test.h"
#endif

// ================= COMMANDS (Serial + voice) =================
#ifndef MAP_NO_DISPLAY
void testDisplay()
{
    Serial.printf("[DISPLAY] CS=%d DC=%d RST=%d BUSY=%d CLK=%d DIN=%d; BUSY before=%d\n",
                  PIN_EPD_CS, PIN_EPD_DC, PIN_EPD_RST, PIN_EPD_BUSY,
                  PIN_SPI_SCK, PIN_SPI_MOSI, digitalRead(PIN_EPD_BUSY));
    display.epd2.selectSPI(SPI, SPISettings(1000000, MSBFIRST, SPI_MODE0));
    display.init(115200, true, 10, false);
    for (int phase = 0; phase < 2; ++phase) {
        Serial.println(phase ? "[DISPLAY] Drawing WHITE with black box" : "[DISPLAY] Drawing BLACK");
        uint32_t started = millis();
        display.setFullWindow();
        display.firstPage();
        do {
            display.fillScreen(phase ? GxEPD_WHITE : GxEPD_BLACK);
            if (phase) display.fillRect(20, 20, 80, 80, GxEPD_BLACK);
        } while (display.nextPage());
        Serial.printf("[DISPLAY] Command finished in %lu ms; BUSY=%d. Confirm panel visually.\n",
                      (unsigned long)(millis() - started), digitalRead(PIN_EPD_BUSY));
        delay(2000);
    }
    firstDraw = true;
    dirty = true;
}
#endif

bool parseId(const char *text, uint16_t *id)
{
    if (!*text) return false;
    uint32_t v = 0;
    for (; *text; text++) {
        if (!isdigit((unsigned char)*text)) return false;
        v = v * 10 + (*text - '0');
        if (v > 65535) return false;
    }
    *id = (uint16_t)v;
    return true;
}

void printHelp()
{
    Serial.print(
        "\nCommands:\n"
        "  tasks              Show tasks\n"
        "  sync               Sync pending edits and fetch backend tasks\n"
        "  wifi               Show connection and pending sync count\n"
        "  clock [seconds]    Set current Unix time if NTP is blocked\n"
        "  voice [text]       Simulate speech recognition output\n"
        "  add [text]         Add a task\n"
        "  check [id]         Check a task\n"
        "  uncheck [id]       Uncheck a task\n"
        "  delete [id]        Delete a task\n"
        "  timer [5m30s]      Start a timer\n"
        "  timers             Show active timers\n"
        "  pause [id]         Pause a timer\n"
        "  resume [id]        Resume a timer\n"
        "  cancel [id]        Cancel a timer\n"
        "  home / pet         Companion home / interact\n"
        "  idle               Show the idle face now\n"
        "  mute               Toggle sound on/off\n"
        "  rec start|stop     Record from the mic like REC; stop prints the clip\n"
#ifdef MAP_STT
        "  test               Record 5 seconds and log recognized text (USB only)\n"
        "  status             Show mic, PSRAM, model partition and memory\n"
        "  stt                Recognize the last recording\n"
#endif
#ifndef MAP_REAL_154
        "  battery [0-100]    Preview the battery indicator\n"
#endif
        "  help               Show commands\n\n");
#ifndef MAP_NO_DISPLAY
    Serial.println("  invert             Swap black/white (saved across restart)");
    Serial.println("  displaytest        Full black/white panel test (1 MHz SPI, 10 ms reset)");
#endif
}

void handleVoice(const char *text);
void serialRecStart();
void serialRecStop();

void handleCommand(char *line)
{
    while (isspace((unsigned char)*line)) line++;
    size_t len = strlen(line);
    while (len && isspace((unsigned char)line[len - 1])) line[--len] = '\0';
    if (!*line) return;

    char *arg = strchr(line, ' ');
    if (arg) {
        *arg++ = '\0';
        while (*arg == ' ') arg++;
    } else {
        arg = line + len;
    }
    for (char *p = line; *p; p++) *p = tolower((unsigned char)*p);

    uint16_t id;
    uint32_t seconds;
    if (!strcmp(line, "tasks")) printTasks();
#ifdef MAP_MUSE
    else if (!strcmp(line, "muse")) {
        if (*arg) sendToMuse(arg);
        else Serial.printf("[MUSE] %s\n", museStatus());
    }
#endif
#ifndef MAP_NO_DISPLAY
    else if (!strcmp(line, "displaytest")) testDisplay();
    else if (!strcmp(line, "invert")) toggleDisplayPolarity();
#endif
    else if (!strcmp(line, "sync")) {
        syncRequested = true;
        lastSyncAttempt = millis() - 5000;
        Serial.println("Sync requested; pending changes stay saved while offline.");
    }
    else if (!strcmp(line, "wifi")) {
        int state = WiFi.status();
        Serial.printf("[WIFI] %s; status=%d; %d pending change(s).\n",
                      state == WL_CONNECTED ? "connected" : "offline", state, pendingRequests);
        Serial.printf("[WIFI] Last disconnect reason=%u\n", (unsigned)wifiLastDisconnectReason);
        Serial.printf("[SYNC] clock=%lld; HTTPS clock=%s; request=%s\n",
                      (long long)time(nullptr), time(nullptr) >= 1700000000 ? "ready" : "WAITING",
                      syncInFlight ? "in progress" : "idle");
        if (state == WL_CONNECTED) {
            Serial.print("[WIFI] IP: "); Serial.println(WiFi.localIP());
            Serial.printf("[WIFI] Signal: %d dBm; channel=%d\n", (int)WiFi.RSSI(), (int)WiFi.channel());
        }
    }
    else if (!strcmp(line, "wifiscan")) {
        Serial.println("[WIFI] Scanning for the configured hotspot (names/password hidden)...");
        int count = WiFi.scanNetworks();
        bool found = false;
        for (int i = 0; i < count; ++i) if (WiFi.SSID(i) == MAP_WIFI_SSID) {
            found = true;
            Serial.printf("[WIFI] Configured hotspot found: signal=%d dBm; channel=%d; security=%d\n",
                          (int)WiFi.RSSI(i), (int)WiFi.channel(i), (int)WiFi.encryptionType(i));
        }
        if (!found) Serial.printf("[WIFI] Configured hotspot NOT found; scan result=%d.\n", count);
        WiFi.scanDelete();
    }
    else if (!strcmp(line, "clock")) {
        uint32_t epoch;
        if (!parseClockEpoch(arg, &epoch)) Serial.println("[SYNC] Use clock <current Unix seconds>, from your computer.");
        else {
            timeval tv = {(time_t)epoch, 0};
            if (settimeofday(&tv, nullptr) == 0) {
                Serial.println("[SYNC] Clock set from USB; HTTPS sync can now run.");
                syncRequested = true;
                lastSyncAttempt = millis() - 5000;
            } else Serial.println("[SYNC] Clock could not be set.");
        }
    }
    else if (!strcmp(line, "voice") && *arg) handleVoice(arg);
    else if (!strcmp(line, "add") && *arg) addTask(arg);
    else if (!strcmp(line, "check") && parseId(arg, &id)) setChecked(id, true);
    else if (!strcmp(line, "uncheck") && parseId(arg, &id)) setChecked(id, false);
    else if (!strcmp(line, "delete") && parseId(arg, &id)) deleteTask(id);
    else if (!strcmp(line, "timer") && *arg) {
        if (parseDuration(arg, &seconds)) startTimer(seconds);
        else Serial.println("Use 5m, 30s, or 5m30s; maximum 60 minutes.");
    }
    else if (!strcmp(line, "timers") || !strcmp(line, "timer")) printTimers();
    else if (!strcmp(line, "pause") && parseId(arg, &id)) setTimerPaused(id, true);
    else if (!strcmp(line, "resume") && parseId(arg, &id)) setTimerPaused(id, false);
    else if (!strcmp(line, "cancel") && parseId(arg, &id)) cancelTimer(id);
    else if (!strcmp(line, "home")) setScreen(Screen::Home);
    else if (!strcmp(line, "idle") && screen != Screen::Listening) enterIdle();
    else if (!strcmp(line, "pet")) { react(Mood::Love); setToast("Hehe :)"); play(SND_CHIRP); buzz(80); }
#ifndef MAP_REAL_154
    else if (!strcmp(line, "battery") && parseId(arg, &id) && id <= 100) {
        batteryPercent = id;
        dirty = true;
    }
#endif
    else if (!strcmp(line, "mute")) {
        muted = !muted;
        if (muted) silence();
        Serial.println(muted ? "Sound muted." : "Sound on.");
    }
    else if (!strcmp(line, "rec") && !strcmp(arg, "start")) serialRecStart();
    else if (!strcmp(line, "rec") && !strcmp(arg, "stop")) serialRecStop();
#ifdef MAP_STT
    else if (!strcmp(line, "stt")) recognizeRecording();
    else if (!strcmp(line, "test")) startSpeechTest();
    else if (!strcmp(line, "status")) printSpeechStatus();
#endif
    else if (!strcmp(line, "help")) printHelp();
    else Serial.println("Unknown or incomplete command. Type help.");
}

#include "voice_commands.h"

// ================= BUTTONS =================

enum class ButtonId { Menu, Rec, Action };
enum class BtnEvent { None, Press, Short, Long, Release };

struct Button {
    ButtonId id;
    uint8_t pin;
    bool raw = false;
    bool down = false;
    bool longFired = false;
    uint32_t changedMs = 0;
    uint32_t pressedMs = 0;
#ifdef MAP_MUSE
    uint32_t pairPromptAtPress = 0;
    bool pairPromptWasVisible = false;
#endif

    Button(ButtonId id, uint8_t pin) : id(id), pin(pin) {}
};

struct ButtonInput {
    ButtonId id;
    BtnEvent event;
    size_t samples;
};

QueueHandle_t buttonQueue = nullptr;

BtnEvent pollButton(Button &button)
{
    constexpr uint32_t DEBOUNCE_MS = 30;
    constexpr uint32_t HOLD_MS = 600;
    bool raw = digitalRead(button.pin) == LOW;
    uint32_t now = millis();
    if (raw != button.raw) {
        button.raw = raw;
        button.changedMs = now;
#ifdef MAP_MUSE
        if (raw && !button.down && button.id == ButtonId::Action) {
            button.pairPromptAtPress = musePairPrompt();
            button.pairPromptWasVisible = musePairPromptVisible(button.pairPromptAtPress);
        }
#endif
    }

    if (raw != button.down && now - button.changedMs >= DEBOUNCE_MS) {
        button.down = raw;
        if (raw) {
            button.pressedMs = button.changedMs;
            button.longFired = false;
            return button.id == ButtonId::Rec ? BtnEvent::Press : BtnEvent::None;
        }
        if (button.id == ButtonId::Rec) return BtnEvent::Release;
        if (button.longFired) return BtnEvent::None;
        return button.changedMs - button.pressedMs >= HOLD_MS ? BtnEvent::Long : BtnEvent::Short;
    }
    if (raw && button.down && button.id != ButtonId::Rec &&
        !button.longFired && now - button.pressedMs >= HOLD_MS) {
        button.longFired = true;
        return BtnEvent::Long;
    }
    return BtnEvent::None;
}

void buttonTask(void *)
{
    Button buttons[] = {
        {ButtonId::Rec, PIN_BTN_REC},
        {ButtonId::Menu, PIN_BTN_MENU},
        {ButtonId::Action, PIN_BTN_ACTION}
    };
    bool recAccepted = false;
    for (;;) {
        for (Button &button : buttons) {
            BtnEvent event = pollButton(button);
            if (event == BtnEvent::None) continue;
#ifdef MAP_MUSE
            if (button.id == ButtonId::Action && (button.pairPromptAtPress || musePairPrompt())) {
                if (event == BtnEvent::Short && button.pairPromptWasVisible)
                    museConfirmPairing(button.pairPromptAtPress);
                continue; // A pairing gesture never reaches the ordinary ACTION handler.
            }
#endif

            ButtonInput input{button.id, event, 0};
            if (button.id == ButtonId::Rec && micOk) {
                portENTER_CRITICAL(&recordingLock);
                if (event == BtnEvent::Press) {
                    recAccepted = !recReserved && !recording;
                    if (recAccepted) { recCount = 0; recording = true; }
                } else if (recAccepted) {
                    recording = false;
#ifdef MAP_STT
                    recReserved = recCount >= SAMPLE_RATE * 3 / 10;
#endif
                }
                bool accepted = recAccepted;
                input.samples = recCount;
                portEXIT_CRITICAL(&recordingLock);
                if (!accepted) continue;
            }
            if (xQueueSend(buttonQueue, &input, 0) != pdTRUE) {
                if (button.id == ButtonId::Rec) {
                    portENTER_CRITICAL(&recordingLock);
                    recording = false;
                    recReserved = false;
                    portEXIT_CRITICAL(&recordingLock);
                    recAccepted = false;
                }
                Serial.println("Button input queue full.");
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void wake()
{
    lastInteractionMs = millis();
    if (idleFace) {
        idleFace = false;
        firstDraw = true; // Deep sleep discards the panel controller's previous-frame state.
        dirty = true;
    }
    if (mood == Mood::Sleep && !reactionEndsMs) setMood(Mood::Idle);
}

void showMicScreen()
{
#ifndef MAP_NO_DISPLAY
    listeningPhase = 0;
#endif
#ifdef MAP_STT
    transcript.state = ReviewState::Hidden;
#endif
    if (micOk) play(SND_REC_START);
    screenBeforeListening = screen;
    setScreen(Screen::Listening);
    reactionEndsMs = 0;
    setMood(Mood::Listen);
}

void showRecording()
{
    showMicScreen();
    if (!micOk) return;

    setToast("Recording (max 8s)");
    buzz(40);
}

void showRecordingResult(size_t samples)
{
    setScreen(screenBeforeListening);
    setMood(Mood::Idle);
    if (!micOk) return;

    unsigned durationMs = samples * 1000 / SAMPLE_RATE;
    Serial.printf("Mic test: recorded %u ms of audio\n", durationMs);

    if (durationMs < 300) {
        setToast("Hold REC to record");
        return;
    }
    char status[48];
    snprintf(status, sizeof(status), "Mic test: %u ms recorded", durationMs);
    setToast(status);
    react(Mood::Happy);
}

// ---- Serial push-to-talk for the PC bridge (voice-test/bridge.py) ----
// "rec start" / "rec stop" act like holding/releasing REC. On stop the clip is
// printed as "AUDIO <samples> <rate> <max samples>", base64 lines of 16-bit little-endian PCM,
// then "AUDIO_END", so the PC can transcribe it with the board's own mic.

void dumpRecording(size_t samples)
{
    static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const uint8_t *p = reinterpret_cast<const uint8_t *>(recBuffer);
    size_t n = samples * sizeof(int16_t);
    char line[80];
    size_t pos = 0;
    Serial.printf("AUDIO %u %u %u\n", (unsigned)samples, (unsigned)SAMPLE_RATE, (unsigned)recMaxSamples);
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16;
        if (i + 1 < n) v |= (uint32_t)p[i + 1] << 8;
        if (i + 2 < n) v |= (uint32_t)p[i + 2];
        line[pos++] = B64[(v >> 18) & 63];
        line[pos++] = B64[(v >> 12) & 63];
        line[pos++] = i + 1 < n ? B64[(v >> 6) & 63] : '=';
        line[pos++] = i + 2 < n ? B64[v & 63] : '=';
        if (pos >= 76) {
            line[pos] = '\0';
            Serial.println(line);
            pos = 0;
        }
    }
    if (pos) {
        line[pos] = '\0';
        Serial.println(line);
    }
    Serial.println("AUDIO_END");
}

void serialRecStart()
{
#ifdef MAP_STT
    if (speechTestRecording || recReserved || (stt_engine_busy() && !wakeScoring)) {
        Serial.println("[TEST] Busy; wait before starting another recording.");
        return;
    }
#endif
    wake();
    if (!micOk) {
        Serial.println("REC_ERROR mic unavailable");
        return;
    }
    portENTER_CRITICAL(&recordingLock);
    recCount = 0;
    recording = true;
    portEXIT_CRITICAL(&recordingLock);
    showRecording();
    Serial.println("REC_STARTED");
}

void serialRecStop()
{
#ifdef MAP_STT
    if (speechTestRecording) { Serial.println("[TEST] Recording stops automatically after 5 seconds."); return; }
#endif
    portENTER_CRITICAL(&recordingLock);
    bool was = recording;
    recording = false;
    size_t samples = recCount;
    portEXIT_CRITICAL(&recordingLock);
    if (!was) {
        Serial.println("REC_ERROR not recording");
        return;
    }
    showRecordingResult(samples);
    dumpRecording(samples);
}

void handleButtons()
{
    if (!buttonQueue) return;

    static const char *const names[] = {"MENU", "REC", "ACTION"};
    static const char *const gestures[] = {"none", "press", "tap", "hold", "release"};
    ButtonInput input;
    while (xQueueReceive(buttonQueue, &input, 0) == pdTRUE) {
        Serial.printf("BTN %s %s\n", names[(int)input.id], gestures[(int)input.event]);
        bool wasIdle = idleFace;
        wake();
        if (wasIdle && input.id != ButtonId::Rec) continue;
        if (input.id == ButtonId::Rec) {
            if (input.event == BtnEvent::Press) showRecording();
            else {
                showRecordingResult(input.samples);
#ifdef MAP_STT
                if (input.samples >= SAMPLE_RATE * 3 / 10) recognizeRecording(true);
#endif
            }
            continue;
        }

        if (screen == Screen::Listening) continue;

        bool hold = input.event == BtnEvent::Long;
#ifdef MAP_STT
        if (transcript.state != ReviewState::Hidden) {
            refreshTranscript();
            if (transcript.state == ReviewState::Working) continue;
            if (input.id == ButtonId::Action &&
                (transcript.state == ReviewState::Heard || transcript.state == ReviewState::MuseReply)) {
                transcript.offset = nextTranscriptPage();
                if (transcript.text[transcript.offset]) continue;
            }
            transcript.state = ReviewState::Hidden;
            if (input.id == ButtonId::Menu && hold) setScreen(Screen::Home);
            continue;
        }
#endif
        if (input.id == ButtonId::Menu) {
            play(SND_CLICK);
            setScreen(hold || screen == Screen::Timers ? Screen::Home
                      : screen == Screen::Home ? Screen::Tasks : Screen::Timers);
            continue;
        }

        switch (screen) {
        case Screen::Home:
            if (!hold) {
                react(Mood::Love);
                setToast("Hehe :)");
                play(SND_CHIRP);
                buzz(80);
            }
            break;
        case Screen::Tasks:
            if (Task *task = taskAt(taskCursor)) {
                if (hold) {
                    bool check = !task->checked;
                    setChecked(task->id, check);
                    if (check) play(SND_CHIRP);
                    else play(SND_CLICK);
                    buzz(check ? 60 : 30);
                } else {
                    taskCursor = (taskCursor + 1) % taskCount();
                    play(SND_CLICK);
                    dirty = true;
                }
            }
            break;
        case Screen::Timers:
            if (timerCount() == 0) {
                startTimer(5 * 60);
            } else if (hold) {
                if (AppTimer *timer = findTimer(selectedTimerId)) {
                    setTimerPaused(timer->id, !timer->paused);
                } else {
                    startTimer(5 * 60);
                }
            } else {
                int nextIndex = (selectedTimerIndex() + 1) % (timerCount() + 1);
                const AppTimer *next = timerAt(nextIndex);
                selectedTimerId = next ? next->id : 0;
                dirty = true;
            }
            play(SND_CLICK);
            break;
        case Screen::Listening:
            break;
        }
    }
}


// ================= SERIAL INPUT =================

void pollSerial()
{
    static char line[192];
    static size_t used = 0;
    while (Serial.available()) {
        int ch = Serial.read();
        if (ch == '\r' || ch == '\n') {
            if (used) {
                line[used] = '\0';
                used = 0;
                wake();
                handleCommand(line);
            }
        } else if (used < sizeof(line) - 1 && ch >= 32) {
            line[used++] = (char)ch;
        }
    }
}

// ================= TIMER EVENTS =================

void updateTimers()
{
    for (auto &t : timers) {
        if (t.active && !t.paused && timerRemainingMs(t) <= 0) {
            removeTimer(t);
            idleFace = false;
            Serial.printf("*** TIMER #%lu FINISHED! ***\n", (unsigned long)t.id);
            char msg[32];
            snprintf(msg, sizeof(msg), "Timer #%lu done!", (unsigned long)t.id);
            setToast(msg);
            if (screen != Screen::Listening) react(Mood::Alert);
            play(SND_ALARM);
            buzz(500);
            lastInteractionMs = millis();
        }
    }

    if (!idleFace && (screen == Screen::Home || screen == Screen::Timers) && soonestTimer()) {
        static uint32_t lastSecond = 0;
        uint32_t second = millis() / 1000;
        if (lastSecond != second) {
            lastSecond = second;
            countdownDirty = true;
        }
    }

}

// ================= SETUP / LOOP =================

void setup()
{
    Preferences displaySettings;
    if (displaySettings.begin("map-display", true)) {
        invertedDisplay = displaySettings.getBool("inverted", false);
        displaySettings.end();
    }
    Serial.begin(115200);
    delay(300);

    pinMode(PIN_HAPTIC, OUTPUT);
    digitalWrite(PIN_HAPTIC, LOW);
    pinMode(PIN_BUZZER, OUTPUT);
    fxQueue = xQueueCreate(8, sizeof(FxRequest));
    xTaskCreatePinnedToCore(fxTask, "fx", 3072, nullptr, 3, nullptr, 1);

    // The e-paper is write-only, so it only needs the MOSI data line.
#ifndef MAP_NO_DISPLAY
    SPI.begin(PIN_SPI_SCK, -1, PIN_SPI_MOSI, PIN_EPD_CS);
    display.epd2.selectSPI(SPI, SPISettings(1000000, MSBFIRST, SPI_MODE0));
    display.init(115200, true, 10, false);
    display.setRotation(EPD_ROTATION);
#else
    Serial.println("MAP running without a display.");
#endif
    beginTaskSync();

    pinMode(PIN_BTN_MENU, INPUT_PULLUP);
    pinMode(PIN_BTN_REC, INPUT_PULLUP);
    pinMode(PIN_BTN_ACTION, INPUT_PULLUP);

    if (!piezoWiringVerified) Serial.println("Piezo muted: add its 100 ohm resistor, then set piezoWiringVerified in config.h.");
    if (!motorWiringVerified) Serial.println("Motor off: fix its driver, then set motorWiringVerified in config.h.");

    allocRecBuffer();
#ifdef MAP_STT
    initWakeAudio();
#endif
    Serial.printf("Recording buffer: %u s%s\n", (unsigned)(recMaxSamples / SAMPLE_RATE),
                  psramFound() ? " (PSRAM)" : "");
    micOk = recBuffer && micBegin();
    if (micOk) {
        micOk = xTaskCreatePinnedToCore(audioTask, "audio", 4096, nullptr, configMAX_PRIORITIES - 1, nullptr, 0) == pdPASS;
    }
    Serial.println(micOk ? "Mic ready." : "Mic init failed (voice via Serial still works).");

    buttonQueue = xQueueCreate(32, sizeof(ButtonInput));
    if (!buttonQueue ||
        xTaskCreatePinnedToCore(buttonTask, "buttons", 3072, nullptr, 3, nullptr, 0) != pdPASS) {
        Serial.println("Button input could not start.");
    }

    printHelp();
#ifdef MAP_STT
    beginWakeWord();
    printSpeechStatus();
#ifdef MAP_MUSE
    beginMuse();
#endif
    Serial.println("[TEST] USB ready. Enter test, then speak. No external wiring needed.");
#endif
    play(SND_CHIRP);
    lastInteractionMs = millis();
}

void loop()
{
#ifdef MAP_MUSE
    static uint32_t lastPrompt = 0;
    static const char *lastMuseStatus = nullptr;
    const uint32_t promptNow = musePairPrompt();
    const char *statusNow = museStatus();
    if (promptNow != lastPrompt || (showingMuseRequest && lastMuseStatus != statusNow)) firstDraw = dirty = true;
    lastPrompt = promptNow;
    lastMuseStatus = statusNow;
    if (!promptNow && screen != Screen::Listening &&
        (transcript.state == ReviewState::Hidden || (showingMuseRequest && transcript.state == ReviewState::Heard))) {
        if (char *reply = takeMuseReply()) {
            transcript.showReply(reply);
            showingMuseRequest = false;
            refreshTranscript();
        }
    }
#endif
    pollSerial();
    handleButtons();
    updateTimers();
    pollTaskSync();
#ifdef MAP_MUSE
    pollCalendarTasks();
#endif
#ifdef MAP_STT
    pollSpeechTest();
    pollWakeWord();
#endif

    portENTER_CRITICAL(&recordingLock);
    bool capturing = recording;
#ifndef MAP_NO_DISPLAY
    bool collectingSamples = capturing && recCount < recMaxSamples;
#ifdef MAP_STT
    collectingSamples = collectingSamples || wakeCapturing;
#endif
#endif
    uint8_t level = micLevel;
    portEXIT_CRITICAL(&recordingLock);
    if (capturing) {
        static uint32_t lastLevelMs = 0;
        if (millis() - lastLevelMs > 250) {
            lastLevelMs = millis();
            Serial.printf("MIC level=%u\n", level);
        }
    }

    if (reactionEndsMs && int32_t(millis() - reactionEndsMs) >= 0) {
        reactionEndsMs = 0;
        setMood(Mood::Idle);
    }
    if (!capturing && screen != Screen::Listening && !reactionEndsMs && !idleFace
#ifdef MAP_STT
        && transcript.state == ReviewState::Hidden
#endif
        && millis() - lastInteractionMs > SLEEP_AFTER_MS) {
        enterIdle();
    }

    // Refreshes block ~0.6 s; audio keeps flowing because the mic has its own task.
    uint32_t redrawDelay = MIN_REDRAW_MS;
#ifdef MAP_REAL_154
    // Countdown updates use partial refreshes at most once a second.
    if (!dirty) redrawDelay = 1000;
#endif
    if (millis() - lastDrawMs >= redrawDelay) {
        if (dirty || countdownDirty) {
            render();
        }
#ifndef MAP_NO_DISPLAY
        else if (screen == Screen::Listening && collectingSamples) {
            listeningPhase = (listeningPhase + 1) % LISTEN_PHASES;
            render();
        }
#endif
    }

    delay(5);
}
