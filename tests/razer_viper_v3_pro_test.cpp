// Runs the production Razer poller against a simulated Viper V3 Pro: 1532:00C1 (dongle) and
// 1532:00C0 (cable). The dongle needs about 60 ms to fetch an answer from the mouse over the air
// (OpenRazer waits 59.9 ms for this model), and a new request sent meanwhile starts that over.
#include "../src/drivers/drivers.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <map>

static long long NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

struct Sim {
    int latencyMs = 1;
    bool online = true;
    int raw = 0;
    bool charging = false;
    bool silent = false;  // another app keeps overwriting the reply
    std::vector<BYTE> request;
    long long sentAt = 0;
};
static std::map<USHORT, Sim> g_sims;

bool HidDev::OpenFeatureOnly(const HidColl& c) { c_ = c; return true; }
void HidDev::Close() {}
bool HidDev::SetFeature(const std::vector<BYTE>& q) {
    Sim& s = g_sims.at(c_.pid);
    s.request = q;
    s.sentAt = NowMs();
    return true;
}
bool HidDev::GetFeature(BYTE, std::vector<BYTE>& r) {
    Sim& s = g_sims.at(c_.pid);
    r = s.request;  // status 00: the request itself, not answered yet
    if (NowMs() - s.sentAt < s.latencyMs) return true;
    if (s.silent) { r[8] = 0x00; return true; }
    r[1] = !s.online ? 0x04 : r[2] == 0x1F ? 0x02 : 0x05;
    r[10] = r[8] == 0x80 ? (BYTE)s.raw : (BYTE)s.charging;
    BYTE crc = 0;
    for (int i = 3; i < 89; i++) crc ^= r[i];
    r[89] = crc;
    return true;
}
std::wstring HidProduct(const HidColl&) { return L"Razer Viper V3 Pro"; }
std::wstring Hex4(USHORT v) { wchar_t b[8]; swprintf(b, 8, L"%04X", v); return b; }
std::vector<HidColl> EnumHid() { return {}; }
int Clamp100(int x) { return x < 0 ? 0 : x > 100 ? 100 : x; }
DeviceKind GuessKind(const std::wstring&) { return DeviceKind::Other; }
DeviceKind KindFromCollections(const std::vector<HidColl>&, USHORT, USHORT) { return DeviceKind::Other; }

static std::vector<DeviceStatus> Poll() {
    PollContext ctx;
    for (auto& [pid, s] : g_sims) {
        HidColl c;
        c.vid = 0x1532;
        c.pid = pid;
        c.path = L"path" + Hex4(pid);
        c.caps.FeatureReportByteLength = 91;
        ctx.colls.push_back(c);
    }
    PollRazer(ctx);
    return ctx.out;
}

#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main() {
    g_sims[0x00C1].latencyMs = 58;

    // Never heard since the app started: off, not asleep.
    g_sims[0x00C1].online = false;
    auto first = Poll();
    CHECK(first.size() == 1 && !first[0].connected && !first[0].asleep);
    g_sims[0x00C1].online = true;

    // On the dongle, every poll reads the current level.
    for (int raw : { 255, 217, 214, 128 }) {
        g_sims[0x00C1].raw = raw;
        auto out = Poll();
        CHECK(out.size() == 1);
        CHECK(out[0].connected && !out[0].asleep && !out[0].charging);
        CHECK(out[0].percent == (raw * 100 + 127) / 255);
        CHECK(out[0].kind == DeviceKind::Mouse);
    }
    Sim& dongle = g_sims[0x00C1];
    const std::wstring key = Poll()[0].key;

    // Asleep: still listed, dimmed, without a level that could pass for a live one.
    dongle.online = false;
    auto out = Poll();
    CHECK(out.size() == 1 && out[0].key == key && out[0].connected && out[0].asleep && out[0].percent == -1);

    // Cable plugged in: the same single entry, live and charging, although the dongle hears nothing.
    g_sims[0x00C0].raw = 140;
    g_sims[0x00C0].charging = true;
    out = Poll();
    CHECK(out.size() == 1 && out[0].key == key && !out[0].asleep && out[0].charging && out[0].percent == 55);

    // Cable pulled while the mouse does not answer over the dongle yet: asleep, not gone.
    const Sim cable = g_sims[0x00C0];
    g_sims.erase(0x00C0);
    out = Poll();
    CHECK(out.size() == 1 && out[0].key == key && out[0].connected && out[0].asleep && !out[0].charging);
    g_sims[0x00C0] = cable;
    CHECK(Poll()[0].charging);

    // Cable pulled: the same entry again, no longer charging.
    g_sims.erase(0x00C0);
    dongle.online = true;
    dongle.raw = 250;
    out = Poll();
    CHECK(out.size() == 1 && out[0].key == key && !out[0].asleep && !out[0].charging && out[0].percent == 98);

    // No valid reply at all: nothing is made up.
    dongle.silent = true;
    CHECK(Poll().empty());
    // Dongle unplugged: reported as gone.
    g_sims.clear();
    out = Poll();
    CHECK(out.size() == 1 && out[0].key == key && !out[0].connected && out[0].percent == -1);
    CHECK(Poll().empty());
    std::puts("razer_viper_v3_pro_test: ok");
    return 0;
}
