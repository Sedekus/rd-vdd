#pragma once
#include <array>
#include "rd_vdd-ioctl.h"

using Edid = std::array<BYTE, 128>;

inline Edid monitorEdid(const RDVDD::VIRTUAL_DISPLAY_ADD_PARAMS& p, const char* name = "ReachRD") {
    Edid d{};
    auto word = [&](size_t pos, UINT value) {
        d[pos] = BYTE(value);
        d[pos+1] = BYTE(value >> 8);
    };
    memset(&d[1], 255, 6);
    constexpr UINT manufacturer = (18 << 10) | (4 << 5) | 4; // RDD, big endian
    d[8] = BYTE(manufacturer >> 8);
    d[9] = BYTE(manufacturer & 255);
    word(10, 0x0041);
    // Fold the remaining GUID bytes into the 32-bit EDID serial.
    UINT tail = (UINT(p.MonitorGuid.Data2) << 16) | p.MonitorGuid.Data3;
    for (BYTE b : p.MonitorGuid.Data4) tail = (tail ^ b) * 16777619u;
    UINT serial = p.MonitorGuid.Data1 ^ tail;
    word(12, serial ? serial : 1);
    word(14, serial >> 16);
    d[17] = 2026 - 1990;
    d[18] = 1;
    d[19] = 4;
    d[20] = 0xa2; // Digital, 8 bpc, HDMI
    d[21] = 53;
    d[22] = 30;
    d[23] = 120; // Gamma 2.2
    d[24] = 0x06; // sRGB and preferred timing
    const BYTE srgb[] = {0xee,0x91,0xa3,0x54,0x4c,0x99,0x26,0x0f,0x50,0x54};
    memcpy(&d[25], srgb, sizeof srgb);
    memset(&d[38], 1, 16); // Unused standard timings

    // DTD: 2200 x 1125 totals, 60 Hz, positive separate sync.
    word(54, 2200 * 1125 * 60 / 10000);
    auto pair = [&](size_t pos, UINT a, UINT b) {
        d[pos] = BYTE(a);
        d[pos+1] = BYTE(b);
        d[pos+2] = BYTE(((a >> 8) << 4) | (b >> 8));
    };
    pair(56, 1920, 280);
    pair(59, 1080, 45);
    d[62] = 88;
    d[63] = 44;
    d[64] = (4 << 4) | 5;
    pair(66, 531, 299); // mm
    d[71] = 0x1e;

    auto text = [&](size_t pos, BYTE tag, const char* value) {
        d[pos+3] = tag;
        auto n = strnlen(value, 13);
        memset(&d[pos+5], ' ', 13);
        memcpy(&d[pos+5], value, n);
        if (n < 13) d[pos+5+n] = '\n';
    };
    text(72, 0xff, p.SerialNumber);
    d[93] = 0xfd;
    d[95] = 24;
    d[96] = 240; // Hz
    d[97] = 10;
    d[98] = 255; // kHz
    d[99] = 120; // 10 MHz units
    d[100] = 1; // Range limits only
    d[101] = '\n';
    memset(&d[102], ' ', 6);
    text(108, 0xfc, name);
    for (size_t i = 0; i < 127; ++i) d[127] -= d[i];
    return d;
}
