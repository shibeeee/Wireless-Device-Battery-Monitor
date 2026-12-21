// Capability + menu choice -> headsetcontrol.exe arguments (src/headset_settings.h).
#include "../src/headset_settings.h"

#include <cstdio>

using namespace headset_settings;

static int failures = 0;
#define CHECK(c)                                                       \
    do {                                                               \
        if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } \
    } while (0)

static std::wstring Join(const std::vector<std::wstring>& v) {
    std::wstring s;
    for (const auto& a : v) s += (s.empty() ? L"" : L" ") + a;
    return s;
}

int main() {
    const unsigned all = kCapLights | kCapSidetone | kCapInactiveTime | kCapVoicePrompts | kCapEqPreset;
    std::vector<std::wstring> argv;

    // Capability names from HeadsetControl 4.3's JSON.
    CHECK(CapFromName("CAP_LIGHTS") == kCapLights);
    CHECK(CapFromName("CAP_SIDETONE") == kCapSidetone);
    CHECK(CapFromName("CAP_INACTIVE_TIME") == kCapInactiveTime);
    CHECK(CapFromName("CAP_VOICE_PROMPTS") == kCapVoicePrompts);
    CHECK(CapFromName("CAP_EQUALIZER_PRESET") == kCapEqPreset);
    CHECK(CapFromName("CAP_BATTERY_STATUS") == 0);
    CHECK(CapFromName("CAP_EQUALIZER") == 0);  // custom curves are not offered
    CHECK(CapFromName("") == 0);

    // Valid choices.
    CHECK(BuildArgs(kCapLights, 0, 0x046d, 0x0af7, Setting::Lights, 0, argv) && Join(argv) == L"-d 046d:0af7 -l 0");
    CHECK(BuildArgs(kCapLights, 0, 0x046d, 0x0af7, Setting::Lights, 1, argv) && Join(argv) == L"-d 046d:0af7 -l 1");
    CHECK(BuildArgs(kCapSidetone, 0, 0x1038, 0x12ad, Setting::Sidetone, 64, argv) && Join(argv) == L"-d 1038:12ad -s 64");
    CHECK(BuildArgs(kCapSidetone, 0, 0x1038, 0x12ad, Setting::Sidetone, 0, argv) && Join(argv) == L"-d 1038:12ad -s 0");
    CHECK(BuildArgs(kCapInactiveTime, 0, 0x1038, 0x12ad, Setting::InactiveTime, 90, argv) && Join(argv) == L"-d 1038:12ad -i 90");
    CHECK(BuildArgs(kCapVoicePrompts, 0, 0x1038, 0x12ad, Setting::VoicePrompts, 1, argv) && Join(argv) == L"-d 1038:12ad -v 1");
    CHECK(BuildArgs(kCapEqPreset, 4, 0xf00b, 0xa00c, Setting::EqPreset, 3, argv) && Join(argv) == L"-d f00b:a00c -p 3");

    // Rejected: capability missing, value not on the menu, unknown device.
    argv = { L"untouched" };
    CHECK(!BuildArgs(kCapSidetone, 0, 0x046d, 0x0af7, Setting::Lights, 0, argv));
    CHECK(!BuildArgs(0, 0, 0x046d, 0x0af7, Setting::Sidetone, 64, argv));
    CHECK(!BuildArgs(all, 4, 0x046d, 0x0af7, Setting::Lights, 2, argv));
    CHECK(!BuildArgs(all, 4, 0x046d, 0x0af7, Setting::Lights, -1, argv));
    CHECK(!BuildArgs(all, 4, 0x046d, 0x0af7, Setting::Sidetone, 50, argv));    // not one of the choices
    CHECK(!BuildArgs(all, 4, 0x046d, 0x0af7, Setting::Sidetone, 999, argv));
    CHECK(!BuildArgs(all, 4, 0x046d, 0x0af7, Setting::InactiveTime, 120, argv));
    CHECK(!BuildArgs(all, 4, 0x046d, 0x0af7, Setting::EqPreset, 4, argv));     // only 0..3
    CHECK(!BuildArgs(all, 4, 0x046d, 0x0af7, Setting::EqPreset, -1, argv));
    CHECK(!BuildArgs(all, 0, 0x046d, 0x0af7, Setting::EqPreset, 0, argv));     // no presets reported
    CHECK(!BuildArgs(all, 4, 0, 0x0af7, Setting::Lights, 0, argv));
    CHECK(!BuildArgs(all, 4, 0x046d, 0, Setting::Lights, 0, argv));
    CHECK(argv.size() == 1 && argv[0] == L"untouched");

    // Menu slots decode only to what the headset offers.
    Setting s;
    int v = -5;
    CHECK(DecodeSlot(0, kCapLights, 0, s, v) && s == Setting::Lights && v == 0);
    CHECK(DecodeSlot(1, kCapLights, 0, s, v) && s == Setting::Lights && v == 1);
    CHECK(!DecodeSlot(2, kCapLights, 0, s, v));
    CHECK(DecodeSlot(5, kCapSidetone, 0, s, v) && s == Setting::Sidetone && v == 128);
    CHECK(DecodeSlot(6, kCapInactiveTime, 0, s, v) && s == Setting::InactiveTime && v == 0);
    CHECK(DecodeSlot(10, kCapInactiveTime, 0, s, v) && s == Setting::InactiveTime && v == 90);
    CHECK(DecodeSlot(12, kCapVoicePrompts, 0, s, v) && s == Setting::VoicePrompts && v == 1);
    CHECK(DecodeSlot(17, kCapEqPreset, 4, s, v) && s == Setting::EqPreset && v == 1);
    CHECK(!DecodeSlot(20, kCapEqPreset, 4, s, v));
    CHECK(!DecodeSlot(13, all, 4, s, v));  // gap between voice prompts and presets
    CHECK(!DecodeSlot(-1, all, 4, s, v));
    CHECK(!DecodeSlot(kSlotCount, all, 99, s, v));
    // Preset count is capped so slots never spill past the headset's range.
    CHECK(DecodeSlot(31, kCapEqPreset, 99, s, v) && v == kMaxEqPresets - 1);

    // Every decodable slot builds valid arguments; slots of different settings never overlap.
    for (int slot = 0; slot < kSlotCount; slot++)
        if (DecodeSlot(slot, all, kMaxEqPresets, s, v)) CHECK(BuildArgs(all, kMaxEqPresets, 1, 1, s, v, argv));
    for (const auto& a : Settings())
        for (const auto& b : Settings())
            if (&a != &b) {
                int an = ChoiceCount(a, all, kMaxEqPresets), bn = ChoiceCount(b, all, kMaxEqPresets);
                CHECK(a.firstSlot + an <= b.firstSlot || b.firstSlot + bn <= a.firstSlot);
                CHECK(a.firstSlot + an <= kSlotCount);
            }

    CHECK(CommandLine(L"C:\\Program Files\\BatteryHub\\headsetcontrol.exe", { L"-d", L"046d:0af7", L"-l", L"0" }) ==
          L"\"C:\\Program Files\\BatteryHub\\headsetcontrol.exe\" -d 046d:0af7 -l 0");

    if (failures) return 1;
    std::printf("headset_settings_test: all passed\n");
    return 0;
}
