// Rules of "Disconnect idle Bluetooth controllers" (src/controller_idle_model.h).
#include "../src/controller_idle_model.h"

#include <cstdio>

using namespace controller_idle;

static int failures = 0;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

static Watch Idle(std::uint64_t idleMs, int interval = 15) {
    Watch w;
    w.enabled = true;
    w.intervalMin = interval;
    w.canWatch = true;
    w.lastActivityMs = 1000000;
    w.nowMs = w.lastActivityMs + idleMs;
    return w;
}

int main() {
    const std::uint64_t min = 60 * 1000;

    // Idle for the whole interval: disconnect.
    CHECK(ShouldDisconnect(Idle(15 * min)));
    CHECK(ShouldDisconnect(Idle(40 * min)));
    // Input within the interval: keep.
    CHECK(!ShouldDisconnect(Idle(15 * min - 1)));
    CHECK(!ShouldDisconnect(Idle(0)));
    // Each interval from the menu.
    for (int m : kIntervals) {
        CHECK(!ShouldDisconnect(Idle(m * min - 1, m)));
        CHECK(ShouldDisconnect(Idle(m * min, m)));
    }

    // Off by default and when switched off.
    CHECK(!ShouldDisconnect(Watch{}));
    {
        Watch w = Idle(60 * min);
        w.enabled = false;
        CHECK(!ShouldDisconnect(w));
    }
    // "Never disconnect this one".
    {
        Watch w = Idle(60 * min);
        w.optedOut = true;
        CHECK(!ShouldDisconnect(w));
    }
    // Activity cannot be read: never.
    {
        Watch w = Idle(60 * min);
        w.canWatch = false;
        CHECK(!ShouldDisconnect(w));
    }
    // Intervals that are not menu choices (a hand-edited registry value) do nothing.
    CHECK(!ShouldDisconnect(Idle(600 * min, 0)));
    CHECK(!ShouldDisconnect(Idle(600 * min, 1)));
    CHECK(!ShouldDisconnect(Idle(600 * min, -5)));
    CHECK(ValidInterval(15) == 15 && ValidInterval(0) == 0 && ValidInterval(7) == 0 && ValidInterval(60) == 60);
    // Clock earlier than the last input: wait.
    {
        Watch w = Idle(0);
        w.nowMs = w.lastActivityMs - 1;
        CHECK(!ShouldDisconnect(w));
    }

    // Axis threshold: drift is not input, a real push is.
    CHECK(!AxisMoved(128, 131, 0, 255));
    CHECK(!AxisMoved(128, 120, 0, 255));
    CHECK(AxisMoved(128, 160, 0, 255));
    CHECK(AxisMoved(0, 1023, 0, 1023));        // trigger pulled
    CHECK(!AxisMoved(32768, 33000, 0, 65535));  // Xbox stick noise
    CHECK(AxisMoved(32768, 45000, 0, 65535));
    CHECK(!AxisMoved(0, 5, -128, 127));
    CHECK(AxisMoved(-100, 100, -128, 127));
    CHECK(AxisMoved(3, 4, 0, 0));   // no range declared (hat-like): any change
    CHECK(!AxisMoved(3, 3, 0, 0));

    // Which pages and usages count.
    CHECK(IsInputPage(0x09) && IsInputPage(0x01) && IsInputPage(0x02) && IsInputPage(0x0C));
    CHECK(!IsInputPage(0x06) && !IsInputPage(0x85) && !IsInputPage(0xFF00) && !IsInputPage(0x20));
    CHECK(IsInputValue(0x01, 0x30) && IsInputValue(0x01, 0x35) && IsInputValue(0x01, 0x39));
    CHECK(!IsInputValue(0x01, 0x40) && !IsInputValue(0x06, 0x20) && !IsInputValue(0xFF00, 0x20));
    CHECK(IsInputValue(0x02, 0xC4) && IsInputValue(0x02, 0xC5));

    // Bluetooth HID paths only.
    CHECK(IsBluetoothHidPath(L"\\\\?\\HID#{00001124-0000-1000-8000-00805f9b34fb}_VID&0002054c_PID&09cc#9&1&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}"));
    CHECK(IsBluetoothHidPath(L"\\\\?\\hid#{00001812-0000-1000-8000-00805F9B34FB}_dev_vid&02045e_pid&0b13_rev&0509#a&1&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}"));
    CHECK(!IsBluetoothHidPath(L"\\\\?\\HID#VID_054C&PID_0CE6&MI_03#8&2&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}"));
    CHECK(!IsBluetoothHidPath(L"\\\\?\\HID#VID_2DC8&PID_3106#7&1&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}"));

    // Bluetooth address from the device node.
    CHECK(BtAddressFromInstance(L"BTHENUM\\DEV_6CFBED129847\\7&1A2B3C&0&BLUETOOTHDEVICE_6CFBED129847") == 0x6CFBED129847ull);
    CHECK(BtAddressFromInstance(L"BTHLE\\DEV_a0b1c2d3e4f5\\8&1&0") == 0xA0B1C2D3E4F5ull);
    CHECK(BtAddressFromInstance(L"BTHENUM\\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002054c") == 0);
    CHECK(BtAddressFromInstance(L"BTHLE\\DEV_12345") == 0);
    CHECK(BtAddressFromInstance(L"BTHLE\\DEV_12345G789ABC\\x") == 0);

    // Signed axes.
    CHECK(SignExtend(0xFF, 8) == -1);
    CHECK(SignExtend(0x7F, 8) == 127);
    CHECK(SignExtend(0x80, 8) == -128);
    CHECK(SignExtend(0x800, 12) == -2048);
    CHECK(SignExtend(5, 16) == 5);

    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("controller_idle_test: all passed\n");
    return 0;
}
