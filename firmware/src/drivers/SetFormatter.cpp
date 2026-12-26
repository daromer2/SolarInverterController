#include "SetFormatter.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

namespace iot {

static bool parseBool(const char* v, bool& out)
{
    if (!strcmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "on"))  { out = true;  return true; }
    if (!strcmp(v, "0") || !strcasecmp(v, "false") || !strcasecmp(v, "off")) { out = false; return true; }
    return false;
}

static bool numericInRange(const SetCommandDef& d, float v)
{
    if (v < d.min || v > d.max) return false;
    if (d.step > 0) {
        float steps = (v - d.min) / d.step;
        if (fabsf(steps - roundf(steps)) > 0.001f) return false;
    }
    return true;
}

// One time token: "22:00", "22", "2200" or "7:30". Returns HHMM or -1.
static int parseTimeToken(const char* s, size_t n)
{
    char buf[8];
    if (n == 0 || n >= sizeof(buf)) return -1;
    memcpy(buf, s, n);
    buf[n] = 0;
    int h = -1, m = 0;
    const char* colon = strchr(buf, ':');
    for (size_t i = 0; i < n; ++i)
        if (!(buf[i] >= '0' && buf[i] <= '9') && buf[i] != ':') return -1;
    if (colon) {
        if (colon == buf || strlen(colon + 1) != 2) return -1;
        h = atoi(buf);
        m = atoi(colon + 1);
    } else if (n == 4) {
        h = (buf[0] - '0') * 10 + (buf[1] - '0');
        m = (buf[2] - '0') * 10 + (buf[3] - '0');
    } else if (n <= 2) {
        h = atoi(buf);
    } else {
        return -1;
    }
    if (h < 0 || h > 23 || m < 0 || m > 59) return -1;
    return h * 100 + m;
}

// "22:00-06:00", "22:00-06:00,13:00-15:00" or "2200,0600,0000,0000" →
// "2200,0600,0000,0000". One window leaves the second as 0000,0000.
static bool normalizeTimeWindows(const char* v, char* out, size_t outLen)
{
    int t[4] = {0, 0, 0, 0};
    int n = 0;
    const char* p = v;
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '-' || *p == ';' || *p == '/') ++p;
        if (!*p) break;
        const char* start = p;
        while (*p && *p != ' ' && *p != ',' && *p != '-' && *p != ';' && *p != '/') ++p;
        if (n >= 4) return false;
        int hm = parseTimeToken(start, (size_t)(p - start));
        if (hm < 0) return false;
        t[n++] = hm;
    }
    if (n != 2 && n != 4) return false;
    snprintf(out, outLen, "%04d,%04d,%04d,%04d", t[0], t[1], t[2], t[3]);
    return true;
}

SetError formatSetCommand(const SetCommandDef& def, const char* value, char out[SET_WIRE_MAX])
{
    out[0] = 0;
    switch (def.arg) {
    case ArgKind::None:
        snprintf(out, SET_WIRE_MAX, "%s", def.fmt);
        return SetError::Ok;

    case ArgKind::Int:
    case ArgKind::Deci:
    case ArgKind::Fixed1: {
        char* end = nullptr;
        float v = strtof(value, &end);
        if (end == value || (end && *end != 0)) return SetError::BadValue;
        if (!numericInRange(def, v)) return SetError::OutOfRange;
        if (def.arg == ArgKind::Fixed1)
            snprintf(out, SET_WIRE_MAX, def.fmt, (double)v);
        else if (def.arg == ArgKind::Deci)
            snprintf(out, SET_WIRE_MAX, def.fmt, (int)lroundf(v * 10.0f));
        else
            snprintf(out, SET_WIRE_MAX, def.fmt, (int)lroundf(v));
        return SetError::Ok;
    }

    case ArgKind::Enum: {
        int idx = -1;
        for (uint8_t i = 0; i < def.nEnum; ++i) {
            if (strcasecmp(value, def.enumLabels[i]) == 0) { idx = i; break; }
        }
        if (idx < 0) {  // allow a numeric index too
            char* end = nullptr;
            long n = strtol(value, &end, 10);
            if (end != value && *end == 0 && n >= 0 && n < def.nEnum) idx = (int)n;
        }
        if (idx < 0) return SetError::BadEnum;
        int wire = def.enumValues ? def.enumValues[idx] : idx;
        snprintf(out, SET_WIRE_MAX, def.fmt, wire);
        return SetError::Ok;
    }

    case ArgKind::Bool: {
        bool b;
        if (!parseBool(value, b)) return SetError::BadValue;
        // fmt = "trueCmd|falseCmd"
        const char* sep = strchr(def.fmt, '|');
        if (!sep) return SetError::BadValue;
        if (b) {
            size_t n = (size_t)(sep - def.fmt);
            if (n >= SET_WIRE_MAX) return SetError::TooLong;
            memcpy(out, def.fmt, n);
            out[n] = 0;
        } else {
            snprintf(out, SET_WIRE_MAX, "%s", sep + 1);
        }
        return SetError::Ok;
    }

    case ArgKind::TimeWindows: {
        char norm[24];
        if (!normalizeTimeWindows(value, norm, sizeof(norm))) return SetError::BadValue;
        int n = snprintf(out, SET_WIRE_MAX, def.fmt, norm);
        if (n < 0 || n >= SET_WIRE_MAX) return SetError::TooLong;
        return SetError::Ok;
    }

    case ArgKind::FlagDeci: {
        // "1,54.0" / "on,54.0" / "0,54.0"; a bare number means enabled.
        const char* comma = strchr(value, ',');
        bool en = true;
        const char* num = value;
        if (comma) {
            char flag[8];
            size_t fl = (size_t)(comma - value);
            if (fl == 0 || fl >= sizeof(flag)) return SetError::BadValue;
            memcpy(flag, value, fl);
            flag[fl] = 0;
            if (!parseBool(flag, en)) return SetError::BadValue;
            num = comma + 1;
        }
        char* end = nullptr;
        float v = strtof(num, &end);
        if (end == num || (end && *end != 0)) return SetError::BadValue;
        if (!numericInRange(def, v)) return SetError::OutOfRange;
        snprintf(out, SET_WIRE_MAX, def.fmt, en ? 1 : 0, (int)lroundf(v * 10.0f));
        return SetError::Ok;
    }

    case ArgKind::String: {
        if (strlen(value) == 0) return SetError::BadValue;
        int n = snprintf(out, SET_WIRE_MAX, def.fmt, value);
        if (n < 0 || n >= SET_WIRE_MAX) return SetError::TooLong;
        return SetError::Ok;
    }
    }
    return SetError::BadValue;
}

const char* setErrorText(SetError e)
{
    switch (e) {
    case SetError::Ok:             return "ok";
    case SetError::UnknownCommand: return "unknown command";
    case SetError::OutOfRange:     return "value out of range";
    case SetError::BadEnum:        return "invalid option";
    case SetError::BadValue:       return "invalid value";
    case SetError::TooLong:        return "value too long";
    }
    return "error";
}

} // namespace iot
