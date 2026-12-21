#include "../src/hotkey_model.h"

#undef NDEBUG
#include <cassert>
#include <cstdio>

using namespace hotkeys;

static Combo C(unsigned mods, unsigned vk) { return Combo{ mods, vk }; }

int main() {
    // Names and parsing
    assert(ComboText(C(kCtrl | kAlt | kShift, 'M')) == L"Ctrl+Alt+Shift+M");
    assert(ComboText(C(kWin | kShift, 'S')) == L"Win+Shift+S");
    assert(ComboText(C(kCtrl, 0x70 + 11)) == L"Ctrl+F12");
    assert(ComboText(C(kCtrl | kAlt, 0)) == L"Ctrl+Alt");
    Combo c;
    assert(ParseCombo(L"ctrl + alt + shift + m", c) && c == C(kCtrl | kAlt | kShift, 'M'));
    assert(ParseCombo(L"Win+Shift+S", c) && c == C(kWin | kShift, 'S'));
    assert(ParseCombo(L"Strg+Del", c) && c == C(kCtrl, 0x2E));
    assert(ParseCombo(L"Win++", c) && c == C(kWin, 0xBB));
    assert(ParseCombo(L"Win+Num +", c) && c == C(kWin, 0x6B));
    assert(ParseCombo(L"Ctrl+Num +", c) && c == C(kCtrl, 0x6B));
    assert(ParseCombo(L"Alt+F4", c) && c == C(kAlt, 0x73));
    assert(!ParseCombo(L"Ctrl+Alt", c));
    assert(ParseCombo(L"Ctrl+Alt", c, true) && c == C(kCtrl | kAlt, 0));
    assert(!ParseCombo(L"Ctrl+M+K", c));
    assert(!ParseCombo(L"mute the mic", c, true));
    assert(!ParseCombo(L"", c, true));
    // Every combo the app can show parses back to itself.
    for (unsigned vk = 1; vk < 0xFF; vk++) {
        Combo in = C(kCtrl | kShift, vk);
        std::wstring text = ComboText(in);
        if (text.find(L"Key ") != std::wstring::npos) continue;
        Combo out;
        assert(ParseCombo(text, out) && out == in);
    }

    // Saved bindings
    Binding b;
    b.enabled = false;
    b.action = Action::DefaultDevice;
    b.combo = { kCtrl | kAlt, '1' };
    b.deviceId = L"{0.0.0.00000000}.{abc}";
    b.deviceName = L"Speakers\t(Realtek)";
    Binding r;
    assert(FromLine(ToLine(b), r));
    assert(!r.enabled && r.action == Action::DefaultDevice && r.combo == b.combo && r.deviceId == b.deviceId);
    assert(r.deviceName == L"Speakers (Realtek)");
    assert(!FromLine(L"1\t3\t3\t49", r));        // device action without a device
    assert(!FromLine(L"1\t9\t3\t49\tid\tn", r));  // unknown action
    assert(!FromLine(L"1\t0\t3\t0", r));          // no key
    assert(!FromLine(L"garbage", r));
    assert(FromLine(L"1\t0\t7\t77", r) && r.action == Action::MicMute && r.deviceId.empty());
    auto defaults = DefaultBindings(true, false);
    assert(defaults.size() == 2 && defaults[0].enabled && !defaults[1].enabled);
    assert(ComboText(defaults[0].combo) == L"Ctrl+Alt+Shift+M" && ComboText(defaults[1].combo) == L"Ctrl+Alt+Shift+D");

    // Switch output device: saved device list
    Binding sw;
    sw.action = Action::SwitchOutput;
    sw.combo = DefaultCombo(Action::SwitchOutput);
    sw.cycle = { { L"{a}", L"Headset" }, { L"{b}", L"Speakers\t(Realtek)" }, { L"{c}", L"Monitor" } };
    assert(FromLine(ToLine(sw), r));
    assert(r.action == Action::SwitchOutput && r.cycle.size() == 3 && r.cycle[1].id == L"{b}" && r.cycle[1].name == L"Speakers (Realtek)");
    assert(ComboText(r.combo) == L"Ctrl+Alt+Shift+O" && ComboText(DefaultCombo(Action::SwitchInput)) == L"Ctrl+Alt+Shift+I");
    assert(!FromLine(L"1\t4\t7\t79\t{a}\tHeadset", r));  // a switch needs two devices
    assert(FromLine(L"1\t5\t7\t73\t{a}\tMic\t{b}\tCam", r) && r.action == Action::SwitchInput && r.cycle.size() == 2);
    assert(!FromLine(L"1\t7\t7\t73\t{a}\tMic\t{b}\tCam", r));  // unknown action
    // Open app volumes: no device
    assert(FromLine(L"1\t6\t7\t86\t\t", r) && r.action == Action::AppVolumes && r.deviceId.empty());
    assert(ComboText(DefaultCombo(Action::AppVolumes)) == L"Ctrl+Alt+Shift+V" && Lookup(DefaultCombo(Action::AppVolumes)).empty());
    assert(Lookup(DefaultCombo(Action::SwitchOutput)).empty() && Lookup(DefaultCombo(Action::SwitchInput)).empty());

    // Switch output device: which device comes next
    const std::vector<std::wstring> two = { L"A", L"B" }, three = { L"A", L"B", L"C" };
    assert(NextDevice(two, L"A", two) == 1);  // two devices toggle
    assert(NextDevice(two, L"B", two) == 0);
    assert(NextDevice(three, L"A", three) == 1);  // three cycle in order
    assert(NextDevice(three, L"B", three) == 2);
    assert(NextDevice(three, L"C", three) == 0);
    assert(NextDevice(three, L"X", three) == 0);  // current default not in the list: the first one
    assert(NextDevice(three, L"", three) == 0);
    assert(NextDevice(three, L"X", { L"B", L"C" }) == 1);  // ... the first one that is there
    assert(NextDevice(three, L"A", { L"A", L"C" }) == 2);  // a missing device is skipped
    assert(NextDevice(three, L"C", { L"B", L"C" }) == 1);  // skipped when wrapping around too
    assert(NextDevice(three, L"B", { L"A", L"B" }) == 0);
    assert(NextDevice(three, L"A", { L"A" }) == -1);       // fewer than two there
    assert(NextDevice(three, L"A", {}) == -1);
    assert(NextDevice({ L"A" }, L"B", { L"A", L"B" }) == -1);  // fewer than two listed
    assert(NextDevice({ L"A", L"A" }, L"A", { L"A" }) == -1);  // the same device twice is one device
    assert(NextDevice(three, L"B", { L"A", L"B", L"C", L"Z" }) == 2);  // other devices don't matter

    // Catalog: every row parses, lookups and search work
    size_t rows = 0;
    const CatalogRow* raw = CatalogRows(rows);
    for (size_t i = 0; i < rows; i++) {
        std::wstring keys = raw[i].keys;
        size_t d = keys.find(L"Digit");
        Combo x;
        bool ok = ParseCombo(d == std::wstring::npos ? keys : keys.substr(0, d) + L"1", x);
        if (!ok) std::wprintf(L"catalog row does not parse: %ls\n", raw[i].keys);
        assert(ok);
    }
    assert(Catalog().size() > rows);  // digit rows expanded
    auto lock = Lookup(C(kWin, 'L'));
    assert(lock.size() == 1 && lock[0]->what == L"Lock the PC" && lock[0]->global);
    assert(Lookup(C(kCtrl | kAlt | kShift, 'M')).empty());  // the default mic shortcut is free
    assert(Lookup(C(kCtrl | kAlt | kShift, 'D')).empty());
    assert(!Lookup(C(kCtrl | kShift, 'M')).empty());          // Discord / Teams mute
    assert(Lookup(C(kWin, '5')).size() == 1);
    assert(Search(L"win+l").size() == 1);
    assert(Search(L"screenshot").size() >= 3);
    assert(Search(L"DISCORD").size() >= 2);
    auto winDigit = Search(L"win");
    size_t taskbarRows = 0;
    for (auto* k : winDigit) if (k->what == L"Open the pinned taskbar app in that position") taskbarRows++;
    assert(taskbarRows == 1);  // a digit group is listed once
    for (auto* k : Search(L"ctrl+alt")) assert((k->combo.mods & (kCtrl | kAlt)) == (kCtrl | kAlt));
    assert(Search(L"").size() < Catalog().size());
    assert(Search(L"zzzz-no-such-thing").empty());
    std::puts("hotkey_model_test: ok");
}
