#pragma once
// "Disconnect idle Bluetooth controllers" (opt-in, off by default): the pure rules, kept apart from
// the Win32 code in controller_idle.cpp so they can be unit tested.
//
// Activity is read from the controller's own HID input reports (each handle gets its own copy, so
// nothing is taken from games). Only buttons, sticks, triggers and the hat count; battery fields,
// counters and vendor data (gyro, timestamps) never do. Nothing is ever sent to the controller.
#include <cstdint>
#include <cwctype>
#include <string>

namespace controller_idle {

// Choices in the menu, in minutes. 0 = off (the default).
constexpr int kIntervals[] = { 10, 15, 30, 60 };

inline int ValidInterval(std::uint32_t minutes) {
    for (int m : kIntervals)
        if ((std::uint32_t)m == minutes) return m;
    return 0;
}

struct Watch {
    bool enabled = false;               // the option is on
    int intervalMin = 0;                // 10 / 15 / 30 / 60
    bool optedOut = false;              // "Never disconnect this one" in the device's menu
    bool canWatch = false;              // at least one of its input collections is open and readable
    std::uint64_t lastActivityMs = 0;   // last real input (or when watching started)
    std::uint64_t nowMs = 0;
};

// Disconnect only with the option on, the controller watched and not opted out, and no input for the
// whole interval. A controller that cannot be watched is never disconnected.
inline bool ShouldDisconnect(const Watch& w) {
    if (!w.enabled || w.optedOut || !w.canWatch) return false;
    if (ValidInterval((std::uint32_t)w.intervalMin) == 0) return false;
    if (w.nowMs < w.lastActivityMs) return false;  // clock oddity: wait
    return w.nowMs - w.lastActivityMs >= (std::uint64_t)w.intervalMin * 60u * 1000u;
}

// How far a stick or trigger must move (in % of its range) to count as input, so stick drift and
// noise do not keep an untouched controller "busy".
constexpr int kAxisThresholdPercent = 8;

inline bool AxisMoved(long baseline, long now, long logicalMin, long logicalMax) {
    long long range = (long long)logicalMax - logicalMin;
    if (range <= 0) return baseline != now;
    long long d = (long long)now - baseline;
    if (d < 0) d = -d;
    return d * 100 >= range * kAxisThresholdPercent;
}

// HID usage pages whose controls are input a player makes: generic desktop (sticks, hat), simulation
// (triggers on Xbox pads), game controls, buttons and consumer (share / home). Battery, sensors and
// vendor pages are left out.
inline bool IsInputPage(unsigned page) {
    return page == 0x01 || page == 0x02 || page == 0x05 || page == 0x09 || page == 0x0C;
}

// Generic desktop usages that are player input: X, Y, Z, Rx, Ry, Rz, slider, dial, wheel, hat switch.
// (Vx/Vy and the motion usages from 0x40 are left out: gyro and accelerometer data.)
inline bool IsInputValue(unsigned page, unsigned usage) {
    if (page == 0x01) return usage >= 0x30 && usage <= 0x39;
    return page == 0x02 || page == 0x05;
}

inline bool ContainsNoCase(const std::wstring& s, const wchar_t* sub) {
    std::wstring a = s, b = sub;
    for (auto& c : a) c = (wchar_t)towlower(c);
    for (auto& c : b) c = (wchar_t)towlower(c);
    return a.find(b) != std::wstring::npos;
}

// A HID interface on a Bluetooth link: classic HID (service 1124) or HID over GATT (service 1812).
inline bool IsBluetoothHidPath(const std::wstring& path) {
    return ContainsNoCase(path, L"{00001124-0000-1000-8000-00805f9b34fb}") ||
           ContainsNoCase(path, L"{00001812-0000-1000-8000-00805f9b34fb}");
}

// Bluetooth address from a main device node id ("BTHENUM\DEV_6CFBED129847\..." or "BTHLE\DEV_..."), 0 if none.
inline std::uint64_t BtAddressFromInstance(const std::wstring& inst) {
    size_t p = inst.find(L"\\DEV_");
    if (p == std::wstring::npos || inst.size() < p + 5 + 12) return 0;
    std::uint64_t a = 0;
    for (size_t i = p + 5; i < p + 5 + 12; i++) {
        wchar_t c = inst[i];
        int v = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'A' && c <= L'F' ? c - L'A' + 10 : c >= L'a' && c <= L'f' ? c - L'a' + 10 : -1;
        if (v < 0) return 0;
        a = a << 4 | (std::uint64_t)v;
    }
    return a;
}

// Sign-extends a raw HID field of `bits` bits (for axes whose logical minimum is negative).
inline long SignExtend(unsigned long raw, unsigned bits) {
    if (bits == 0 || bits >= 32) return (long)raw;
    unsigned long mask = 1ul << (bits - 1);
    raw &= (mask << 1) - 1;
    return (long)((raw ^ mask)) - (long)mask;
}

}  // namespace controller_idle
