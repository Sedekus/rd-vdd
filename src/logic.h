#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "rd_vdd-ioctl.h"
#include "edid.h"

namespace RDVDD {
struct AdapterState {
    volatile LONG ready;
    void finish(NTSTATUS status) { InterlockedExchange(&ready, status >= 0); }
    bool isReady() { return InterlockedCompareExchange(&ready, 0, 0) != 0; }
};

constexpr UINT limit = 10;
constexpr UINT cursorMaxPixels = 256;
inline VIRTUAL_DISPLAY_ADD_PARAMS permanentMonitor(UINT i = 0) {
    VIRTUAL_DISPLAY_ADD_PARAMS p{1920,1080,60,{},"ReachRD","0041"};
    memcpy(&p.MonitorGuid, "ReachRD-session1", sizeof(GUID));
    if (i) {
        p.MonitorGuid.Data4[7] += BYTE(i);
        sprintf_s(p.SerialNumber, "%04u", 41+i);
    }
    return p;
}
struct Request {
    ULONG code;
    size_t in, out;
};
constexpr Request requests[] = {
    {IOCTL_APPLY_SETTINGS, 0, 0},
    {IOCTL_GET_WATCHDOG, 0, sizeof(VIRTUAL_DISPLAY_GET_WATCHDOG_OUT)},
    {IOCTL_DRIVER_PING, 0, 0},
    {IOCTL_LIST_MONITORS, 0, sizeof(MONITOR_LIST)},
    {IOCTL_GET_TARGET_BY_ID, sizeof(GUID), sizeof(VIRTUAL_DISPLAY_ADD_OUT)},
    {IOCTL_OFFER_MODE_BY_ID, sizeof(SELECTED_MODE), sizeof(VIRTUAL_DISPLAY_ADD_OUT)},
    {IOCTL_REFRESH_DESCRIPTION_BY_ID, sizeof(SELECTED_MODE), sizeof(VIRTUAL_DISPLAY_ADD_OUT)},
    {IOCTL_PING_BY_ID, sizeof(GUID), 0},
    {IOCTL_ADD_VIRTUAL_DISPLAY, sizeof(VIRTUAL_DISPLAY_ADD_PARAMS), sizeof(VIRTUAL_DISPLAY_ADD_OUT)},
    {IOCTL_REMOVE_VIRTUAL_DISPLAY, sizeof(VIRTUAL_DISPLAY_REMOVE_PARAMS), 0},
    {IOCTL_GET_TARGET, 0, sizeof(VIRTUAL_DISPLAY_ADD_OUT)},
    {IOCTL_OFFER_MODE, sizeof(MODE_REQUEST), sizeof(VIRTUAL_DISPLAY_ADD_OUT)},
    {IOCTL_REFRESH_DESCRIPTION, sizeof(MODE_REQUEST), sizeof(VIRTUAL_DISPLAY_ADD_OUT)},
    {IOCTL_SET_RENDER_ADAPTER, sizeof(VIRTUAL_DISPLAY_SET_RENDER_ADAPTER_PARAMS), 0},
    {IOCTL_GET_PROTOCOL_VERSION, 0, sizeof(VIRTUAL_DISPLAY_GET_PROTOCOL_VERSION_OUT)}
};

inline bool validSizes(ULONG code, size_t in, size_t out) {
    for (auto spec : requests)
        if (code == spec.code) return spec.in == in && spec.out == out;
    return false;
}

struct VirtualMonitorMode {
    DWORD Width, Height, VSync; // mHz
    bool operator==(const VirtualMonitorMode& rhs) const {
        return Width == rhs.Width && Height == rhs.Height && VSync == rhs.VSync;
    }
};

inline VirtualMonitorMode modeOf(const VIRTUAL_DISPLAY_ADD_PARAMS& p) {
    auto hz = p.RefreshRate;
    return {p.Width, p.Height, hz < 1000 ? hz * 1000 : hz};
}

inline bool validMode(VirtualMonitorMode m) {
    return m.Width >= 320 && m.Width <= 7680 && m.Height >= 200 && m.Height <= 4320 &&
           m.VSync >= 24000 && m.VSync <= 240000;
}

inline bool validAdd(const VIRTUAL_DISPLAY_ADD_PARAMS& p, bool duplicate, size_t count) {
    return !duplicate && count < limit && p.MonitorGuid != GUID_NULL && validMode(modeOf(p)) &&
        memchr(p.DeviceName, 0, sizeof p.DeviceName) &&
        memchr(p.SerialNumber, 0, sizeof p.SerialNumber);
}

inline UINT permanentCount(DWORD value) { return value <= limit ? value : 1; }
inline LUID chooseRender(LUID configured, LUID hint) {
    return configured.LowPart || configured.HighPart ? configured : hint;
}
inline UINT period(DWORD value) { return value >= 1 && value <= 60 ? value : 3; }
inline bool expired(ULONGLONG deadline, ULONGLONG now) { return deadline && now >= deadline; }

inline bool validName(const wchar_t* name) {
    if (!*name || wcslen(name)>13) return false;
    for (; *name; ++name) if (*name<32 || *name>126) return false;
    return true;
}

inline bool validEdid(const BYTE* data, DWORD bytes) {
    constexpr BYTE header[]{0,255,255,255,255,255,255,0};
    if ((bytes!=128 && bytes!=256) || memcmp(data,header,8) ||
        data[18]!=1 || data[19]>4 || data[126]!=bytes/128-1) return false;
    for (DWORD i=0; i<bytes; i+=128) {
        BYTE sum=0;
        for (DWORD j=0; j<128; ++j) sum+=data[i+j];
        if (sum) return false;
    }
    return true;
}

struct ExtraModes {
    VirtualMonitorMode values[64]{};
    UINT count{};
    void parse(const wchar_t* text) {
        while (*text && count<std::size(values)) {
            auto number = [&]() {
                UINT n=0;
                while (*text>=L'0' && *text<=L'9') {
                    if (n>24000) return 0u;
                    n=n*10+(*text++-L'0');
                }
                return n;
            };
            VIRTUAL_DISPLAY_ADD_PARAMS p{};
            p.Width=number();
            if (*text==L'x') {
                ++text;
                p.Height=number();
                if (*text==L'@') {
                    ++text;
                    p.RefreshRate=number();
                    if ((!*text || *text==L',') && validMode(modeOf(p))) values[count++]=modeOf(p);
                }
            }
            while (*text && *text!=L',') ++text;
            if (*text) ++text;
        }
    }
};

constexpr wchar_t settingsPath[]=L"SOFTWARE\\ReachRD\\VDD";
struct Options {
    UINT count=1, seconds=3;
    ExtraModes extra{};
    char name[14]{};
    BYTE edid[256]{};
    DWORD bytes{};
    wchar_t gpu[128]{};
};

constexpr UINT historyLimit = 16;
constexpr DWORD historyVersion = 1;
struct ModeHistory {
    DWORD version;
    GUID guid;
    DWORD count;
    std::array<VirtualMonitorMode, historyLimit> items;
};
static_assert(sizeof(ModeHistory) == 216);

inline auto historyName(const GUID& id) {
    constexpr wchar_t prefix[] = L"MonitorModes_";
    std::array<wchar_t, std::size(prefix) + 2 * sizeof(GUID)> name{};
    std::copy_n(prefix, std::size(prefix)-1, name.begin());
    auto bytes = reinterpret_cast<const BYTE*>(&id);
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    size_t pos = std::size(prefix)-1;
    for (size_t i = 0; i < sizeof id; ++i) {
        name[pos++] = hex[bytes[i] >> 4];
        name[pos++] = hex[bytes[i] & 15];
    }
    return name;
}

inline ModeHistory readHistory(const ModeHistory& raw, ULONG type, size_t bytes, const GUID& id) {
    if (type != REG_BINARY || bytes != sizeof raw || raw.version != historyVersion ||
        raw.guid != id || raw.count > historyLimit) return {};
    for (UINT i = 0; i < raw.count; ++i) {
        if (!validMode(raw.items[i])) return {};
        for (UINT j = 0; j < i; ++j)
            if (raw.items[i] == raw.items[j]) return {};
    }
    return raw;
}

inline VirtualMonitorMode initialMode(const ModeHistory& history) {
    return history.count ? history.items[0] : modeOf(permanentMonitor());
}

enum class UpdateApi { None, V1, V2 };
constexpr UpdateApi updateApi(bool modern, bool v2, bool v1) {
    if (modern && v2) return UpdateApi::V2;
    return v1 ? UpdateApi::V1 : UpdateApi::None;
}

inline constexpr UINT mode_scale_factors[] = {100, 50, 75, 125, 150};
inline auto scaledModes(VirtualMonitorMode m) {
    std::array<VirtualMonitorMode, std::size(mode_scale_factors)*2> modes{};
    size_t i = 0;
    for (auto factor : mode_scale_factors) {
        VirtualMonitorMode scaled{m.Width*factor/100, m.Height*factor/100, m.VSync};
        modes[i++] = scaled;
        scaled.VSync *= 2;
        modes[i++] = scaled;
    }
    return modes;
}

// A duplicate and a full table both forbid insertion, even if a hole precedes the duplicate.
inline UINT freeSlot(const GUID (&ids)[limit], UINT capacity, const GUID& id) {
    UINT index = limit;
    if (capacity > limit || id == GUID_NULL) return limit;
    for (UINT i = 0; i < capacity; ++i) {
        if (ids[i] == id) return limit;
        if (ids[i] == GUID_NULL && index == limit) index = i;
    }
    return index;
}

inline bool permanentId(const GUID& id) {
    for (UINT i=0; i<limit; ++i)
        if (id==permanentMonitor(i).MonitorGuid) return true;
    return false;
}

inline UINT connector(const GUID (&active)[limit], const GUID (&saved)[limit],
                      UINT capacity, const GUID& id) {
    auto fallback = freeSlot(active, capacity, id);
    if (fallback == limit) return limit;
    UINT unused = limit, replaceable = limit;
    for (UINT i = 0; i < capacity; ++i) {
        if (active[i] != GUID_NULL) continue;
        if (saved[i] == id) return i;
        if (saved[i] == GUID_NULL && unused == limit) unused = i;
        if (replaceable == limit && !permanentId(saved[i])) replaceable = i;
    }
    if (unused != limit) return unused;
    return replaceable == limit ? fallback : replaceable;
}

static constexpr VirtualMonitorMode s_DefaultModes[] = {
    {1920, 1080, 60000},
    {1600, 900, 60000},
    {1920, 1200, 60000},
    {2560, 1600, 60000},
    {3440, 1440, 60000},
    {800, 600, 30000},
    {800, 600, 59940},
    {800, 600, 60000},
    {800, 600, 72000},
    {800, 600, 90000},
    {800, 600, 120000},
    {800, 600, 144000},
    {800, 600, 240000},
    {1280, 720, 30000},
    {1280, 720, 59940},
    {1280, 720, 60000},
    {1280, 720, 72000},
    {1280, 720, 90000},
    {1280, 720, 120000},
    {1280, 720, 144000},
    {1366, 768, 30000},
    {1366, 768, 59940},
    {1366, 768, 60000},
    {1366, 768, 72000},
    {1366, 768, 90000},
    {1366, 768, 120000},
    {1366, 768, 144000},
    {1366, 768, 240000},
    {1920, 1080, 30000},
    {1920, 1080, 59940},
    {1920, 1080, 72000},
    {1920, 1080, 90000},
    {1920, 1080, 120000},
    {1920, 1080, 144000},
    {1920, 1080, 240000},
    {2560, 1440, 30000},
    {2560, 1440, 59940},
    {2560, 1440, 60000},
    {2560, 1440, 72000},
    {2560, 1440, 90000},
    {2560, 1440, 120000},
    {2560, 1440, 144000},
    {2560, 1440, 240000},
    {3840, 2160, 30000},
    {3840, 2160, 59940},
    {3840, 2160, 60000},
    {3840, 2160, 72000},
    {3840, 2160, 90000},
    {3840, 2160, 120000},
    {3840, 2160, 144000},
    {3840, 2160, 240000},

};

inline bool canRotate(VirtualMonitorMode m) {
    return m.Width != m.Height && m.Width >= 320 && m.Width <= 4320 &&
           m.Height >= 320 && m.Height <= 4320;
}

// Each default may also need exact 60 Hz. Include the request and all prior pairs.
constexpr size_t maxModes = 2 * std::size(s_DefaultModes) + 2 * std::size(mode_scale_factors)
                          + 2 + 2 * historyLimit + 2 * std::size(ExtraModes{}.values);
struct ModeList {
    std::array<VirtualMonitorMode, maxModes> values{};
    UINT count{};

    template<class Input, class Output, class Convert>
    NTSTATUS monitorModes(const Input& in, Output& out, Convert convert) const {
        out.PreferredMonitorModeIdx = 0;
        out.MonitorModeBufferOutputCount = count;
        if (!in.MonitorModeBufferInputCount) return STATUS_SUCCESS;
        if (in.MonitorModeBufferInputCount < count) return STATUS_BUFFER_TOO_SMALL;
        copyTo([&](UINT i, auto m) { in.pMonitorModes[i] = convert(m); });
        return STATUS_SUCCESS;
    }

    template<class Input, class Output, class Convert>
    NTSTATUS targetModes(const Input& in, Output& out, Convert convert) const {
        out.TargetModeBufferOutputCount = count;
        if (!in.TargetModeBufferInputCount) return STATUS_SUCCESS;
        if (in.TargetModeBufferInputCount < count) return STATUS_BUFFER_TOO_SMALL;
        copyTo([&](UINT i, auto m) { in.pTargetModes[i] = convert(m); });
        return STATUS_SUCCESS;
    }

    template<class Put>
    void copyTo(Put put) const {
        for (UINT i = 0; i < count; ++i) put(i, values[i]);
    }
};

inline ModeList buildModes(VirtualMonitorMode preferred, bool fractional, const ModeHistory& recent = {}, const ExtraModes& extra = {}) {
    ModeList list{};
    auto add = [&](VirtualMonitorMode m) {
        // Match FillSignalInfo on adapters limited to integer Hz.
        if (!fractional) m.VSync = (m.VSync + 499) / 1000 * 1000;
        for (UINT i = 0; i < list.count; ++i)
            if (list.values[i] == m) return;
        list.values[list.count++] = m;
    };
    auto pair = [&](VirtualMonitorMode m) {
        add(m);
        if (canRotate(m)) add({m.Height, m.Width, m.VSync});
    };
    if (preferred.Width) pair(preferred);
    for (UINT i=0; i<extra.count; ++i) pair(extra.values[i]);
    for (UINT i = 0; i < recent.count; ++i) pair(recent.items[i]);
    if (preferred.Width)
        for (auto m : scaledModes(preferred)) add(m);
    float hz = preferred.VSync / 1000.f;
    float ratio = hz ? (std::min)(1.f, hz / roundf(hz)) : 1.f;
    for (auto m : s_DefaultModes) {
        if (m.VSync == 60000) add(m);
        if (!(m.VSync % 1000)) m.VSync = DWORD(m.VSync * ratio);
        add(m);
    }
    return list;
}

template<class Create, class Save>
inline NTSTATUS addWithHistory(const GUID& id, VirtualMonitorMode requested, const ModeHistory& recent,
                               bool fractional, Create create, Save save, const ExtraModes& extra = {}) {
    auto status = create(buildModes(requested, fractional, recent, extra));
    if (status < 0) return status;
    ModeHistory next{historyVersion, id, 1, {requested}};
    for (UINT i = 0; i < recent.count && next.count < historyLimit; ++i)
        if (!(recent.items[i] == requested)) next.items[next.count++] = recent.items[i];
    save(next);
    return status;
}

}
