#pragma once

bool voiceNumber(const char *text, char *out, size_t capacity)
{
    if (!*text || strlen(text) >= 96) return false;
    bool digits = true;
    for (const char *p = text; *p; ++p) if (!isdigit((unsigned char)*p)) digits = false;
    if (digits) {
        if (strlen(text) >= capacity) return false;
        while (text[0] == '0' && text[1]) ++text;
        strlcpy(out, text, capacity);
        return true;
    }
    const char *ones[] = {"zero","one","two","three","four","five","six","seven","eight","nine",
                          "ten","eleven","twelve","thirteen","fourteen","fifteen","sixteen","seventeen","eighteen","nineteen"};
    const char *tens[] = {"twenty","thirty","forty","fifty","sixty","seventy","eighty","ninety"};
    char words[96]; strlcpy(words, text, sizeof(words));
    unsigned long long value = 0;
    bool pendingTens = false;
    char *save = nullptr;
    for (char *word = strtok_r(words, " ", &save); word; word = strtok_r(nullptr, " ", &save)) {
        int number = -1;
        for (int i = 0; i < 20; ++i) if (!strcmp(word, ones[i])) number = i;
        for (int i = 0; i < 8; ++i) if (!strcmp(word, tens[i])) number = (i + 2) * 10;
        if (number < 0 || value > 100000000) return false;
        if (pendingTens) {
            if (number > 9) return false;
            value += number; pendingTens = false;
        } else if (number >= 20) { value = value * 100 + number; pendingTens = true; }
        else value = value * (number >= 10 ? 100 : 10) + number;
    }
    return snprintf(out, capacity, "%llu", value) < (int)capacity;
}

void handleVoice(const char *transcript)
{
    if (!transcript || !*transcript) { setToast("No speech recognized"); return; }
#ifdef MAP_MUSE
    if (const char *request = museVoiceRequest(transcript)) {
        showingMuseRequest = true;
        setToast(sendToMuse(request));
        return;
    }
#endif
    char text[256];
    if (strlen(transcript) >= sizeof(text)) { setToast("Voice command too long"); return; }
    strlcpy(text, transcript, sizeof(text));
    for (char *p = text; *p; ++p) {
        *p = tolower((unsigned char)*p);
        if (*p == '.' || *p == ',' || *p == '!' || *p == '?' || *p == '#' || *p == '-') *p = ' ';
    }
    char *begin = text;
    while (*begin == ' ') ++begin;
    char *end = begin + strlen(begin);
    while (end > begin && end[-1] == ' ') *--end = 0;
    // The recognizer sometimes adds a stray word for a breath or "uh" ("u uncheck task three").
    // Skip up to two leading words when a command verb follows them.
    static const char *const verbs[] = {"add", "check", "complete", "finish", "done", "mark", "uncheck", "reopen",
                                        "undo", "delete", "remove", "set", "start", "timer", "pause", "resume",
                                        "cancel"};
    char *word = begin;
    for (int skipped = 0; skipped <= 2 && *word; ++skipped) {
        size_t n = strcspn(word, " ");
        bool verb = false;
        for (const char *v : verbs) if (strlen(v) == n && !strncmp(word, v, n)) verb = true;
        if (verb) { begin = word; break; }
        word += n;
        while (*word == ' ') ++word;
    }
    char *arg = strchr(begin, ' ');
    if (arg) { *arg++ = 0; while (*arg == ' ') ++arg; }
    else arg = end;
    char timerVerb[] = "timer";
    if (!strcmp(begin, "set") || !strcmp(begin, "start")) {
        if (!strncmp(arg, "a timer ", 8)) arg += 2;          // "set a timer for ten minutes"
        else if (!strncmp(arg, "the timer ", 10)) arg += 4;
        if (!strncmp(arg, "timer ", 6)) { begin = timerVerb; arg += 6; }
    }
    if (!strcmp(begin, "add")) {
        if (!strncmp(arg, "task ", 5)) arg += 5;
        addTask(arg); return;
    }
    bool check = !strcmp(begin, "check") || !strcmp(begin, "complete") ||
                 !strcmp(begin, "finish") || !strcmp(begin, "done") || !strcmp(begin, "mark");
    bool uncheck = !strcmp(begin, "uncheck") || !strcmp(begin, "reopen") || !strcmp(begin, "undo");
    bool remove = !strcmp(begin, "delete") || !strcmp(begin, "remove");
    if (check || uncheck || remove) {
        if (!strncmp(arg, "task ", 5)) arg += 5;
        if (!strncmp(arg, "id ", 3)) arg += 3;
        if (!strncmp(arg, "number ", 7)) arg += 7;
        const char *suffixes[] = {" as done", " done", " complete", " completed"};
        for (const char *suffix : suffixes) {
            size_t n = strlen(arg), tail = strlen(suffix);
            if (n > tail && !strcmp(arg + n - tail, suffix)) arg[n - tail] = 0;
        }
        char id[sizeof(Task::serverId)];
        if (voiceNumber(arg, id, sizeof(id))) {
            for (auto &task : tasks) if (task.used && !task.deleted && !strcmp(task.serverId, id)) {
                if (remove) deleteTask(task.id);
                else setChecked(task.id, check);
                return;
            }
        }
        Serial.println("[VOICE] No matching backend task ID; no task changed.");
        setToast("Task ID not found"); return;
    }
    if (!strcmp(begin, "timer") || !strcmp(begin, "pause") || !strcmp(begin, "resume") || !strcmp(begin, "cancel")) {
        char command[256];
        char number[32];
        if (!strcmp(begin, "timer")) {
            if (!strncmp(arg, "for ", 4)) arg += 4;
            char *unit = strrchr(arg, ' ');
            if (unit) {
                *unit++ = 0;
                bool minutes = !strcmp(unit, "minute") || !strcmp(unit, "minutes");
                bool seconds = !strcmp(unit, "second") || !strcmp(unit, "seconds");
                if ((!minutes && !seconds) || !voiceNumber(arg, number, sizeof(number))) {
                    setToast("Say timer five minutes"); return;
                }
                snprintf(command, sizeof(command), "timer %s%c", number, minutes ? 'm' : 's');
            } else snprintf(command, sizeof(command), "timer %s", arg);
        } else {
            if (!strncmp(arg, "timer ", 6)) arg += 6;
            if (!voiceNumber(arg, number, sizeof(number))) { setToast("Timer ID not found"); return; }
            snprintf(command, sizeof(command), "%.6s %s", begin, number);
        }
        handleCommand(command); return;
    }
    Serial.println("[VOICE] Say add, complete, uncheck, or delete task followed by its backend ID.");
    setToast("Use add/check/delete task");
}
