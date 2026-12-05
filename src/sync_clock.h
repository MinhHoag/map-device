#pragma once
#include <stdint.h>

inline bool parseClockEpoch(const char *text, uint32_t *epoch)
{
    uint64_t value = 0;
    if (!text || !*text) return false;
    for (const char *p = text; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        value = value * 10 + (*p - '0');
        if (value > 4102444800ULL) return false;
    }
    if (value < 1700000000ULL) return false;
    *epoch = (uint32_t)value;
    return true;
}

#include <stdio.h>
#include <string.h>
#include <time.h>

inline bool parseHttpClock(const char *text, struct tm *out)
{
    char weekday[4], month[4], zone[4];
    int day, year, hour, minute, second, consumed = 0;
    if (!text || sscanf(text, "%3s, %d %3s %d %d:%d:%d %3s%n", weekday,
                        &day, month, &year, &hour, &minute, &second, zone, &consumed) != 8 ||
        text[consumed] || strcmp(zone, "GMT")) return false;
    const char *months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *found = strstr(months, month);
    if (strlen(month) != 3 || !found || (found - months) % 3 || year < 2023 || year > 2099 ||
        day < 1 || day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
        second < 0 || second > 59) return false;
    *out = {};
    out->tm_year = year - 1900; out->tm_mon = (found - months) / 3; out->tm_mday = day;
    out->tm_hour = hour; out->tm_min = minute; out->tm_sec = second;
    return true;
}
