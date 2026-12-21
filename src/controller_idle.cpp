#include "controller_idle.h"

#include <bluetoothapis.h>
#include <setupapi.h>
#include <initguid.h>
#include <devpkey.h>

#include <algorithm>

#include "controller_idle_model.h"
#include "drivers/drivers.h"  // HidContainer
#include "hid.h"

// bthioctl.h is not in MinGW. Documented in the WDK ("IOCTL_BTH_DISCONNECT_DEVICE"): the input is the
// remote device's 8-byte Bluetooth address; it disconnects the link and does not unpair.
#ifndef IOCTL_BTH_DISCONNECT_DEVICE
#define IOCTL_BTH_DISCONNECT_DEVICE CTL_CODE(0x41 /* FILE_DEVICE_BLUETOOTH */, 0x03, METHOD_BUFFERED, FILE_ANY_ACCESS)
#endif

namespace controller_idle {

namespace {

constexpr DWORD kCheckEveryMs = 15 * 1000;

// Milliseconds that do not advance while the PC sleeps, so a controller is not "idle for 8 hours"
// the moment the PC wakes up.
unsigned long long NowMs() {
    ULONGLONG t = 0;
    QueryUnbiasedInterruptTime(&t);  // 100 ns units
    return t / 10000;
}

std::wstring Hex12(unsigned long long a) {
    wchar_t b[16];
    swprintf(b, 16, L"%012llX", a);
    return b;
}

// Container id -> Bluetooth address, from the main device nodes (BTHENUM\DEV_..., BTHLE\DEV_...).
std::map<std::wstring, unsigned long long> BluetoothAddresses() {
    std::map<std::wstring, unsigned long long> out;
    HDEVINFO di = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (di == INVALID_HANDLE_VALUE) return out;
    SP_DEVINFO_DATA dd{ sizeof(dd) };
    for (DWORD i = 0; SetupDiEnumDeviceInfo(di, i, &dd); i++) {
        wchar_t inst[512];
        if (!SetupDiGetDeviceInstanceIdW(di, &dd, inst, 512, nullptr)) continue;
        if (wcsncmp(inst, L"BTHENUM\\DEV_", 12) && wcsncmp(inst, L"BTHLE\\DEV_", 10)) continue;
        unsigned long long addr = BtAddressFromInstance(inst);
        GUID g{};
        DEVPROPTYPE t;
        if (!addr || !SetupDiGetDevicePropertyW(di, &dd, &DEVPKEY_Device_ContainerId, &t, (PBYTE)&g, sizeof(g), nullptr, 0) ||
            t != DEVPROP_TYPE_GUID)
            continue;
        wchar_t s[64];
        StringFromGUID2(g, s, 64);
        out[s] = addr;
    }
    SetupDiDestroyDeviceInfoList(di);
    return out;
}

// One input field that counts as player input (stick, trigger, hat, ...).
struct ValueField {
    UCHAR reportId;
    USAGE page, usage;
    USHORT link;
    LONG logicalMin, logicalMax;
    USHORT bits;
    bool hat;
};

}  // namespace

// A Bluetooth controller's gamepad collection, held open read-only with a read always pending.
struct Disconnector::Reader {
    std::wstring container;
    HANDLE h = INVALID_HANDLE_VALUE;
    OVERLAPPED ov{};
    std::vector<BYTE> buf;
    PHIDP_PREPARSED_DATA pp = nullptr;
    std::vector<ValueField> values;
    std::vector<UCHAR> buttonReports;  // report ids that carry input-page buttons
    // Last accepted state per report id: buttons pressed, field values, and the raw bytes for
    // reports with no decodable input fields.
    struct State { std::vector<USAGE_AND_PAGE> buttons; std::vector<long> values; std::vector<BYTE> raw; bool seen = false; };
    std::map<UCHAR, State> state;

    bool Open(const HidColl& c, const std::wstring& cont) {
        container = cont;
        h = CreateFileW(c.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                        FILE_FLAG_OVERLAPPED, nullptr);
        if (h == INVALID_HANDLE_VALUE || !HidD_GetPreparsedData(h, &pp)) return false;
        HIDP_CAPS caps{};
        if (HidP_GetCaps(pp, &caps) != HIDP_STATUS_SUCCESS || !caps.InputReportByteLength) return false;
        if (USHORT n = caps.NumberInputValueCaps) {
            std::vector<HIDP_VALUE_CAPS> vc(n);
            if (HidP_GetValueCaps(HidP_Input, vc.data(), &n, pp) == HIDP_STATUS_SUCCESS) {
                for (USHORT i = 0; i < n; i++) {
                    const auto& v = vc[i];
                    if (v.ReportCount > 1) continue;  // arrays: not sticks or triggers
                    USAGE lo = v.IsRange ? v.Range.UsageMin : v.NotRange.Usage;
                    USAGE hi = v.IsRange ? v.Range.UsageMax : v.NotRange.Usage;
                    for (unsigned u = lo; u <= hi && u - lo < 32; u++) {
                        if (!IsInputValue(v.UsagePage, u)) continue;
                        values.push_back({ v.ReportID, v.UsagePage, (USAGE)u, v.LinkCollection, v.LogicalMin, v.LogicalMax,
                                           v.BitSize, v.UsagePage == 0x01 && u == 0x39 });
                    }
                }
            }
        }
        if (USHORT n = caps.NumberInputButtonCaps) {
            std::vector<HIDP_BUTTON_CAPS> bc(n);
            if (HidP_GetButtonCaps(HidP_Input, bc.data(), &n, pp) == HIDP_STATUS_SUCCESS)
                for (USHORT i = 0; i < n; i++)
                    if (IsInputPage(bc[i].UsagePage)) buttonReports.push_back(bc[i].ReportID);
        }
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        buf.assign(caps.InputReportByteLength, 0);
        return ov.hEvent && Arm();
    }
    bool Arm() {
        ResetEvent(ov.hEvent);
        return ReadFile(h, buf.data(), (DWORD)buf.size(), nullptr, &ov) || GetLastError() == ERROR_IO_PENDING;
    }
    // True when the report shows real input compared with the last accepted one.
    bool IsActivity(DWORD n) {
        if (!n || !pp) return false;
        const UCHAR id = buf[0];
        State& st = state[id];
        const bool decodable = std::find(buttonReports.begin(), buttonReports.end(), id) != buttonReports.end() ||
                               std::any_of(values.begin(), values.end(), [&](const ValueField& f) { return f.reportId == id; });
        if (!decodable) {
            // Vendor-format report: any change counts, so a controller in such a mode is never idle.
            std::vector<BYTE> raw(buf.begin(), buf.begin() + n);
            bool changed = st.seen && raw != st.raw;
            st.raw = std::move(raw);
            st.seen = true;
            return changed;
        }
        std::vector<USAGE_AND_PAGE> pressed(128);
        ULONG count = (ULONG)pressed.size();
        if (HidP_GetUsagesEx(HidP_Input, 0, pressed.data(), &count, pp, (PCHAR)buf.data(), (ULONG)buf.size()) == HIDP_STATUS_SUCCESS)
            pressed.resize(count);
        else
            pressed.clear();
        pressed.erase(std::remove_if(pressed.begin(), pressed.end(), [](const USAGE_AND_PAGE& u) { return !IsInputPage(u.UsagePage); }),
                      pressed.end());
        std::sort(pressed.begin(), pressed.end(), [](const USAGE_AND_PAGE& a, const USAGE_AND_PAGE& b) {
            return a.UsagePage != b.UsagePage ? a.UsagePage < b.UsagePage : a.Usage < b.Usage;
        });
        std::vector<long> now;
        for (const auto& f : values) {
            if (f.reportId != id) continue;
            ULONG raw = 0;
            if (HidP_GetUsageValue(HidP_Input, f.page, f.link, f.usage, &raw, pp, (PCHAR)buf.data(), (ULONG)buf.size()) !=
                HIDP_STATUS_SUCCESS)
                raw = 0;
            now.push_back(f.logicalMin < 0 ? SignExtend(raw, f.bits) : (long)raw);
        }
        bool active = false;
        if (st.seen) {
            auto same = [](const USAGE_AND_PAGE& a, const USAGE_AND_PAGE& b) { return a.UsagePage == b.UsagePage && a.Usage == b.Usage; };
            active = pressed.size() != st.buttons.size() || !std::equal(pressed.begin(), pressed.end(), st.buttons.begin(), same);
            size_t k = 0;
            for (const auto& f : values) {
                if (f.reportId != id) continue;
                if (k < now.size() && k < st.values.size()) {
                    long lo = f.logicalMin, hi = f.logicalMax;
                    if (hi <= lo && f.bits && f.bits < 32) { lo = 0; hi = (long)((1ul << f.bits) - 1); }
                    if (f.hat ? now[k] != st.values[k] : AxisMoved(st.values[k], now[k], lo, hi)) active = true;
                }
                k++;
            }
        }
        // The baseline moves only on accepted input. Slow stick drift that adds up past the threshold
        // counts as input once, which only keeps the controller connected a little longer.
        if (!st.seen || active) {
            st.buttons = std::move(pressed);
            st.values = std::move(now);
            st.seen = true;
        }
        return active;
    }
    ~Reader() {
        if (h != INVALID_HANDLE_VALUE) {
            DWORD n;
            if (ov.hEvent) {
                CancelIoEx(h, &ov);
                GetOverlappedResult(h, &ov, &n, TRUE);  // the buffer must outlive the cancelled read
            }
            CloseHandle(h);
        }
        if (pp) HidD_FreePreparsedData(pp);
        if (ov.hEvent) CloseHandle(ov.hEvent);
    }
};

Disconnector::Disconnector(Notify notify, Log log) : notify_(std::move(notify)), log_(std::move(log)) {}

Disconnector::~Disconnector() { Stop(); }

bool Disconnector::Start(IRefreshSink& sink) {
    if (thread_) return true;
    sink_ = &sink;
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    rescan_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    thread_ = stop_ && rescan_ ? CreateThread(nullptr, 0, ThreadMain, this, 0, nullptr) : nullptr;
    return thread_ != nullptr;
}

void Disconnector::Stop() {
    if (thread_) {
        SetEvent(stop_);
        WaitForSingleObject(thread_, 5000);
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    if (stop_) CloseHandle(stop_);
    if (rescan_) CloseHandle(rescan_);
    stop_ = rescan_ = nullptr;
}

void Disconnector::DevicesChanged() {
    if (rescan_) SetEvent(rescan_);
}

void Disconnector::Configure(int intervalMin, std::vector<Target> targets) {
    intervalMin = ValidInterval((std::uint32_t)intervalMin);
    if (!intervalMin) targets.clear();
    std::sort(targets.begin(), targets.end(), [](const Target& a, const Target& b) { return a.container < b.container; });
    AcquireSRWLockExclusive(&lock_);
    bool changed = intervalMin != interval_ || targets.size() != targets_.size();
    for (size_t i = 0; !changed && i < targets.size(); i++)
        changed = targets[i].container != targets_[i].container || targets[i].optedOut != targets_[i].optedOut ||
                  targets[i].key != targets_[i].key;
    interval_ = intervalMin;
    targets_ = std::move(targets);
    ReleaseSRWLockExclusive(&lock_);
    if (changed) DevicesChanged();
}

DWORD WINAPI Disconnector::ThreadMain(LPVOID self) {
    static_cast<Disconnector*>(self)->Run();
    return 0;
}

void Disconnector::Run() {
    Reopen();
    unsigned long long lastCheck = NowMs();
    for (;;) {
        std::vector<HANDLE> hs = { stop_, rescan_ };
        for (auto& r : readers_) hs.push_back(r->ov.hEvent);
        DWORD w = WaitForMultipleObjects((DWORD)hs.size(), hs.data(), FALSE, readers_.empty() ? INFINITE : kCheckEveryMs);
        if (w == WAIT_OBJECT_0) break;
        if (w == WAIT_OBJECT_0 + 1) {
            Reopen();
            continue;
        }
        if (w == WAIT_TIMEOUT) {
            lastCheck = NowMs();
            Check();
            continue;
        }
        size_t i = w - WAIT_OBJECT_0 - 2;
        if (i >= readers_.size()) break;  // WAIT_FAILED: should not happen, do not spin
        Reader& r = *readers_[i];
        DWORD n = 0;
        bool read = GetOverlappedResult(r.h, &r.ov, &n, FALSE) != FALSE;
        if (read && r.IsActivity(n)) lastActivity_[r.container] = NowMs();
        // A failed read means the controller went away: drop it (it then counts as not watched).
        if (!read || !r.Arm()) readers_.erase(readers_.begin() + i);
        // Checking here as well keeps a controller that floods reports from starving the timer.
        if (NowMs() - lastCheck >= kCheckEveryMs) {
            lastCheck = NowMs();
            Check();
        }
    }
    readers_.clear();
}

void Disconnector::Reopen() {
    readers_.clear();
    AcquireSRWLockShared(&lock_);
    activeInterval_ = interval_;
    active_ = targets_;
    ReleaseSRWLockShared(&lock_);
    if (!activeInterval_ || active_.empty()) {
        lastActivity_.clear();
        address_.clear();
        return;
    }
    std::map<std::wstring, unsigned long long> seen;  // containers watched now, with their activity
    address_ = BluetoothAddresses();
    for (const HidColl& c : EnumHid()) {
        if (c.page() != 0x01 || (c.usage() != 0x04 && c.usage() != 0x05)) continue;  // joystick / gamepad only
        if (!IsBluetoothHidPath(c.path)) continue;
        std::wstring cont = HidContainer(c.path);
        if (cont.empty()) continue;
        auto t = std::find_if(active_.begin(), active_.end(), [&](const Target& x) { return _wcsicmp(x.container.c_str(), cont.c_str()) == 0; });
        if (t == active_.end() || t->optedOut) continue;
        if (readers_.size() >= MAXIMUM_WAIT_OBJECTS - 2) break;
        auto r = std::make_unique<Reader>();
        if (!r->Open(c, t->container)) {
            if (log_) log_(L"idle: cannot read " + t->name + L" (" + Hex4(c.vid) + L":" + Hex4(c.pid) + L"), never disconnected");
            continue;
        }
        // Keep the idle time across reopens; a controller seen for the first time starts now.
        auto prev = lastActivity_.find(t->container);
        seen[t->container] = prev != lastActivity_.end() ? prev->second : NowMs();
        if (log_) log_(L"idle: watching " + t->name + L" (" + Hex4(c.vid) + L":" + Hex4(c.pid) + L")");
        readers_.push_back(std::move(r));
    }
    lastActivity_ = std::move(seen);  // gone controllers start over when they come back
}

bool Disconnector::DisconnectAddress(unsigned long long addr, DWORD& error) {
    error = ERROR_NOT_FOUND;
    BLUETOOTH_FIND_RADIO_PARAMS params{ sizeof(params) };
    HANDLE radio = nullptr;
    HBLUETOOTH_RADIO_FIND find = BluetoothFindFirstRadio(&params, &radio);
    if (!find) {
        error = GetLastError();
        return false;
    }
    bool ok = false;
    do {
        ULONGLONG a = addr;  // BTH_ADDR
        DWORD got = 0;
        if (DeviceIoControl(radio, IOCTL_BTH_DISCONNECT_DEVICE, &a, sizeof(a), nullptr, 0, &got, nullptr)) ok = true;
        else error = GetLastError();
        CloseHandle(radio);
        radio = nullptr;
    } while (!ok && BluetoothFindNextRadio(find, &radio));
    if (radio) CloseHandle(radio);
    BluetoothFindRadioClose(find);
    return ok;
}

void Disconnector::Check() {
    const unsigned long long now = NowMs();
    for (const Target& t : active_) {
        auto last = lastActivity_.find(t.container);
        Watch w;
        w.enabled = activeInterval_ > 0;
        w.intervalMin = activeInterval_;
        w.optedOut = t.optedOut;
        w.canWatch = last != lastActivity_.end() &&
                     std::any_of(readers_.begin(), readers_.end(), [&](const std::unique_ptr<Reader>& r) { return r->container == t.container; });
        w.lastActivityMs = w.canWatch ? last->second : now;
        w.nowMs = now;
        if (!ShouldDisconnect(w)) continue;
        auto addr = address_.find(t.container);
        if (addr == address_.end()) {
            for (const auto& [c, a] : address_)
                if (_wcsicmp(c.c_str(), t.container.c_str()) == 0) addr = address_.find(c);
        }
        if (addr == address_.end()) {
            if (log_) log_(L"idle: " + t.name + L" idle, but no Bluetooth address found; left connected");
            last->second = now;  // try again after another interval
            continue;
        }
        DWORD err = 0;
        if (DisconnectAddress(addr->second, err)) {
            if (log_) log_(L"idle: disconnected " + t.name + L" [" + Hex12(addr->second) + L"] after " + std::to_wstring(activeInterval_) + L" min idle");
            lastActivity_.erase(last);
            if (notify_) notify_(t.key, t.name, activeInterval_);
            if (sink_) sink_->RequestRefresh(3000);
        } else {
            if (log_) log_(L"idle: disconnecting " + t.name + L" [" + Hex12(addr->second) + L"] failed, error " + std::to_wstring(err));
            last->second = now;  // do not retry every 15 s
        }
    }
}

}  // namespace controller_idle
