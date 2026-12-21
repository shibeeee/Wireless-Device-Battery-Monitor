// Sony WH-1000XM6 headphones over Bluetooth.
// Windows does not always show a battery level for them, so they are asked directly over Sony's
// RFCOMM service {956c7b26-d49a-4ba8-b03f-b17d393cb6e2} (the one the Sound Connect app uses),
// with read-only "MDR" commands: the protocol info query the app always sends first, then the
// battery query (frame format in sony_headphones_protocol.h).
// Tried are paired, connected devices named "WH-1000XM6" and, as headphones can be renamed, any
// audio device carrying Sony's vendor id. If another app on this PC holds the channel, the read fails.
// Each read runs on its own thread: a slow Bluetooth link must not hold up the other devices.
#include <winsock2.h>
#include <ws2bth.h>

#include "drivers.h"
#include "sony_headphones_protocol.h"

#include <setupapi.h>
#include <initguid.h>
#include <devpkey.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <cwctype>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

namespace {

// {956c7b26-d49a-4ba8-b03f-b17d393cb6e2}
const GUID kSonyMdr = { 0x956c7b26, 0xd49a, 0x4ba8, { 0xb0, 0x3f, 0xb1, 0x7d, 0x39, 0x3c, 0xb6, 0xe2 } };

const DEVPROPKEY kIsConnected = { { 0x83DA6326, 0x97A6, 0x4088, { 0x94, 0x53, 0xA1, 0x92, 0x3F, 0x57, 0x3B, 0x29 } }, 15 };

struct Headphones {
    std::wstring name;
    std::wstring container;
    ULONGLONG addr = 0;
    bool classic = false;  // connected over Bluetooth Classic
    bool le = false;       // connected over Bluetooth LE (Windows' "LE Audio")
};

std::wstring Upper(std::wstring s) {
    for (auto& ch : s) ch = towupper(ch);
    return s;
}

bool Connected(HDEVINFO di, SP_DEVINFO_DATA& dd) {
    DEVPROPTYPE t;
    DEVPROP_BOOLEAN conn = DEVPROP_FALSE;
    return SetupDiGetDevicePropertyW(di, &dd, &kIsConnected, &t, (PBYTE)&conn, sizeof(conn), nullptr, 0) &&
           t == DEVPROP_TYPE_BOOLEAN && conn != DEVPROP_FALSE;
}

// The container id groups the Classic and LE nodes of one device; the Bluetooth fallback uses it as key.
std::wstring Container(HDEVINFO di, SP_DEVINFO_DATA& dd, const wchar_t* inst) {
    DEVPROPTYPE t;
    GUID container{};
    wchar_t g[64];
    if (SetupDiGetDevicePropertyW(di, &dd, &DEVPKEY_Device_ContainerId, &t, (PBYTE)&container, sizeof(container), nullptr, 0) &&
        StringFromGUID2(container, g, 64))
        return g;
    return inst;
}

// Every paired pair of headphones this driver knows, connected or not.
std::vector<Headphones> FindHeadphones() {
    std::vector<Headphones> found;
    std::set<std::wstring> sonyAudio;     // addresses with an audio sink node carrying Sony's vendor id
    std::set<std::wstring> leContainers;  // containers connected over LE
    std::vector<std::wstring> hexes;      // address text of each entry in `found`
    HDEVINFO di = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (di == INVALID_HANDLE_VALUE) return found;
    SP_DEVINFO_DATA dd{ sizeof(dd) };
    for (DWORD i = 0; SetupDiEnumDeviceInfo(di, i, &dd); i++) {
        wchar_t inst[512];
        if (!SetupDiGetDeviceInstanceIdW(di, &dd, inst, 512, nullptr)) continue;
        std::wstring id = Upper(inst);
        if (id.rfind(L"BTHLE\\DEV_", 0) == 0) {
            if (Connected(di, dd)) leContainers.insert(Container(di, dd, inst));
            continue;
        }
        // Audio sink profile: BTHENUM\{0000110B-...}_VID&0002054C_PID&....\...&<address>_C00000000.
        // The vendor id comes from the USB list (0002) or the Bluetooth SIG list (0001).
        if (id.rfind(L"BTHENUM\\{0000110B-", 0) == 0) {
            size_t tail = id.rfind(L"_C00000000");
            if ((id.find(L"_VID&0002054C_") != std::wstring::npos || id.find(L"_VID&0001054C_") != std::wstring::npos) &&
                tail != std::wstring::npos && tail >= 12)
                sonyAudio.insert(id.substr(tail - 12, 12));
            continue;
        }
        // The device node itself: BTHENUM\DEV_<12 hex digits address>\...
        if (id.rfind(L"BTHENUM\\DEV_", 0) != 0) continue;
        std::wstring hex = id.substr(12, 12);
        wchar_t* end = nullptr;
        ULONGLONG addr = wcstoull(hex.c_str(), &end, 16);
        if (hex.size() != 12 || !addr || *end) continue;
        DEVPROPTYPE t;
        wchar_t name[256] = {};
        if (!SetupDiGetDevicePropertyW(di, &dd, &DEVPKEY_Device_FriendlyName, &t, (PBYTE)name, sizeof(name) - sizeof(wchar_t),
                                       nullptr, 0) ||
            t != DEVPROP_TYPE_STRING)
            continue;
        found.push_back({ name, Container(di, dd, inst), addr, Connected(di, dd), false });
        hexes.push_back(hex);
    }
    SetupDiDestroyDeviceInfoList(di);
    std::vector<Headphones> out;
    for (size_t i = 0; i < found.size(); i++) {
        if (Upper(found[i].name).find(L"WH-1000XM6") == std::wstring::npos && !sonyAudio.count(hexes[i])) continue;
        found[i].le = leContainers.count(found[i].container) != 0;
        out.push_back(found[i]);
    }
    return out;
}

bool StartWinsock() {
    static bool ok = [] {
        WSADATA wsa;
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    return ok;
}

// Waits until `s` is readable (read) or connected (write). Returns false on timeout or error.
bool WaitSocket(SOCKET s, bool forWrite, int timeoutMs) {
    fd_set set, err;
    FD_ZERO(&set);
    FD_ZERO(&err);
    FD_SET(s, &set);
    FD_SET(s, &err);
    timeval tv{ timeoutMs / 1000, (timeoutMs % 1000) * 1000 };
    int r = select(0, forWrite ? nullptr : &set, forWrite ? &set : nullptr, &err, &tv);
    return r > 0 && FD_ISSET(s, &set) && !FD_ISSET(s, &err);
}

bool SendAll(SOCKET s, const std::vector<std::uint8_t>& data) {
    return send(s, (const char*)data.data(), (int)data.size(), 0) == (int)data.size();
}

// Runs the read-only conversation in SonyHeadphones::Session over Sony's RFCOMM channel.
// `why` gets the step that failed, for `--dump`.
bool ReadBattery(ULONGLONG addr, SonyHeadphones::Battery& battery, std::wstring& why) {
    SOCKET s = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM);
    if (s == INVALID_SOCKET) {
        why = L"no Bluetooth socket, error " + std::to_wstring(WSAGetLastError());
        return false;
    }
    u_long nonBlocking = 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
    // As SonyHeadphonesClient does, which is known to work with the WH-1000XM6.
    ULONG on = TRUE;
    setsockopt(s, SOL_RFCOMM, SO_BTH_AUTHENTICATE, (const char*)&on, sizeof(on));
    setsockopt(s, SOL_RFCOMM, SO_BTH_ENCRYPT, (const char*)&on, sizeof(on));
    SOCKADDR_BTH sa{};
    sa.addressFamily = AF_BTH;
    sa.btAddr = addr;
    sa.serviceClassId = kSonyMdr;  // Windows looks the RFCOMM channel up over SDP
    sa.port = 0;
    int err = connect(s, (sockaddr*)&sa, sizeof(sa)) == 0 ? 0 : WSAGetLastError();
    if (err == WSAEWOULDBLOCK) {
        err = 0;
        if (!WaitSocket(s, true, 8000)) {
            int len = sizeof(err);
            getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&err, &len);
            if (!err) err = WSAETIMEDOUT;
        }
    }
    SonyHeadphones::Session session;
    if (err) {
        why = L"could not connect to Sony's service, error " + std::to_wstring(err);
    } else if (SendAll(s, session.Begin(GetTickCount64()))) {
        why = L"connected, but the headphones sent nothing";
        const ULONGLONG deadline = GetTickCount64() + 5000;  // one limit for the whole exchange
        while (!session.Done()) {
            ULONGLONG now = GetTickCount64();
            if (now >= deadline) break;
            std::vector<std::uint8_t> query = session.Poll(now);
            if (!query.empty() && !SendAll(s, query)) break;
            if (!WaitSocket(s, false, (int)std::min<ULONGLONG>(deadline - now, 100))) continue;
            char chunk[512];
            int n = recv(s, chunk, sizeof(chunk), 0);
            if (n <= 0) {
                why = L"the headphones closed the connection";  // or another app took it
                break;
            }
            std::vector<std::uint8_t> acks = session.Receive((const std::uint8_t*)chunk, (size_t)n);
            why = session.GotInfo() ? L"the headphones answered, but not with a battery level"
                                    : L"the headphones sent data, but no answer to the first question";
            if (!acks.empty() && !SendAll(s, acks)) break;
        }
    } else {
        why = L"connected, but sending failed";
    }
    closesocket(s);
    if (!session.Done()) return false;
    battery = session.Result();
    return true;
}

// The last reading of one pair of headphones, shared with the thread that reads it.
struct Reader {
    std::mutex mutex;
    std::condition_variable finished;
    bool busy = false;
    bool have = false;
    int failures = 0;
    ULONGLONG readAt = 0, nextAt = 0;
    SonyHeadphones::Battery battery;
};

// Read at every poll, so plugging in the charger shows up soon, but not again within the short bursts of
// polls that device events cause: every session is extra traffic on the link that carries the music.
constexpr ULONGLONG kMinGapMs = 10 * 1000;
constexpr ULONGLONG kBackoffMs = 5 * 60 * 1000;      // after three failures in a row
constexpr ULONGLONG kKeepReadingMs = 3 * 60 * 1000;  // an older one may have the charging state wrong

void Read(std::shared_ptr<Reader> r, ULONGLONG addr) {
    SonyHeadphones::Battery b;
    std::wstring why;
    bool ok = ReadBattery(addr, b, why);
    std::lock_guard<std::mutex> lock(r->mutex);
    ULONGLONG now = GetTickCount64();
    if (ok) {
        r->battery = b;
        r->have = true;
        r->readAt = now;
    }
    r->failures = ok ? 0 : r->failures + 1;
    r->nextAt = now + (r->failures >= 3 ? kBackoffMs : kMinGapMs);
    r->busy = false;
    r->finished.notify_all();
}

}  // namespace

void PollSonyHeadphones(PollContext& ctx) {
    static std::map<ULONGLONG, std::shared_ptr<Reader>> readers;
    std::map<ULONGLONG, std::shared_ptr<Reader>> connected;  // the others are forgotten, so a reconnect reads at once
    for (const Headphones& h : FindHeadphones()) {
        if (!h.classic && !h.le) continue;  // never page a device that is not connected (it would only time out)
        if (!StartWinsock()) return;
        auto it = readers.find(h.addr);
        std::shared_ptr<Reader> r = it != readers.end() ? it->second : std::make_shared<Reader>();
        connected[h.addr] = r;

        std::unique_lock<std::mutex> lock(r->mutex);
        if (!r->busy && GetTickCount64() >= r->nextAt) {
            r->busy = true;
            std::thread(Read, r, h.addr).detach();
        }
        // Usually done well within this; otherwise the next poll picks the reading up.
        r->finished.wait_for(lock, std::chrono::seconds(3), [&] { return !r->busy; });
        if (!r->have || GetTickCount64() - r->readAt > kKeepReadingMs) continue;

        DeviceStatus s;
        s.key = L"bt:" + h.container;  // the Bluetooth fallback's key, so it skips these headphones
        s.name = h.name;
        s.via = L"Bluetooth";
        s.kind = DeviceKind::Headset;
        s.percent = r->battery.level;
        s.charging = r->battery.charging;
        s.full = r->battery.full;
        s.graceSec = 180;  // a busy link should not make them flicker
        ctx.out.push_back(s);
    }
    readers.swap(connected);
}

// Charging status as the headphones send it: 0 not charging, 1 charging, 2 unknown, 3 charged.
std::wstring DumpSonyHeadphones() {
    std::wstring out = L"\nSony headphones paired with this PC:\n";
    std::vector<Headphones> list = FindHeadphones();
    if (list.empty()) out += L"  none\n";
    for (const Headphones& h : list) {
        out += L"  " + h.name + L"  [" + (h.classic ? L"connected" : h.le ? L"connected over LE Audio only" : L"not connected to this PC") + L"]";
        SonyHeadphones::Battery b;
        std::wstring why;
        if (!h.classic && !h.le) out += L"\n";
        else if (!StartWinsock()) out += L"  no Winsock\n";
        else if (ReadBattery(h.addr, b, why)) out += L"  battery " + std::to_wstring(b.level) + L"%" + L", charging status " + std::to_wstring(b.status) + L"\n";
        else out += L"  read failed: " + why + L"\n";
    }
    return out;
}
