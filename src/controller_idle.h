#pragma once
// "Disconnect idle Bluetooth controllers" (opt-in, off by default).
//
// Watches the gamepad HID collections of the Bluetooth controllers BatteryHub lists, read-only with
// a read always pending (each handle gets its own copy of every report, so games lose nothing).
// When a controller sends no real input (buttons, sticks, triggers, hat) for the chosen interval,
// its Bluetooth link is closed with IOCTL_BTH_DISCONNECT_DEVICE on the local radio. That is a
// plain disconnect: the controller stays paired and reconnects with its home / PS button.
// Nothing is ever written to the controller itself, and BluetoothRemoveDevice (unpair) is never used.
//
// A controller whose input cannot be read, or that sends vendor-format reports (for example a
// DualSense switched to full reports by Steam: its timestamps change constantly), counts as busy
// and is never disconnected.
#include <windows.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "event_source.h"

namespace controller_idle {

struct Target {
    std::wstring key;        // device key (settings, notification)
    std::wstring name;       // shown in the notification
    std::wstring container;  // Windows device container id of the controller ("{...}")
    bool optedOut = false;   // "Never disconnect this one"
};

class Disconnector final : public IEventSource {
public:
    // Called on the watcher thread after a controller was disconnected.
    using Notify = std::function<void(const std::wstring& key, const std::wstring& name, int minutes)>;
    using Log = std::function<void(const std::wstring&)>;
    Disconnector(Notify notify, Log log);
    ~Disconnector() override;
    Disconnector(const Disconnector&) = delete;
    Disconnector& operator=(const Disconnector&) = delete;

    bool Start(IRefreshSink& sink) override;
    void Stop() override;
    void DevicesChanged() override;

    // Thread-safe. intervalMin 0 turns the feature off (every handle is closed).
    void Configure(int intervalMin, std::vector<Target> targets);

private:
    struct Reader;
    static DWORD WINAPI ThreadMain(LPVOID self);
    void Run();
    void Reopen();
    void Check();
    bool DisconnectAddress(unsigned long long addr, DWORD& error);

    Notify notify_;
    Log log_;
    IRefreshSink* sink_ = nullptr;
    HANDLE thread_ = nullptr, stop_ = nullptr, rescan_ = nullptr;
    SRWLOCK lock_ = SRWLOCK_INIT;
    int interval_ = 0;              // guarded by lock_
    std::vector<Target> targets_;   // guarded by lock_
    // Watcher thread only:
    int activeInterval_ = 0;
    std::vector<Target> active_;
    std::vector<std::unique_ptr<Reader>> readers_;
    std::map<std::wstring, unsigned long long> lastActivity_;  // container -> ms (unbiased: sleep not counted)
    std::map<std::wstring, unsigned long long> address_;       // container -> Bluetooth address
};

}  // namespace controller_idle
