# BatteryHub

Battery levels of wireless mice, headsets, keyboards and controllers on the Windows taskbar.

This is a fork of [krisgfx9/Wireless-Device-Battery-Monitor](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor). I use it with a Sony WH-1000XM6 and a Razer Viper V3 Pro, so those two get the most attention here.

![Battery levels on the taskbar](docs/screenshot.png)

<a href="https://github.com/shibeeee/Wireless-Device-Battery-Monitor/releases/latest/download/BatteryHub-Setup.exe"><img src="docs/get-app.svg" alt="Download BatteryHub"></a>

Windows 10 or 11. If the original BatteryHub is installed, this replaces it and keeps your settings. It isn't code-signed, so SmartScreen may block it the first time: choose **More info**, then **Run anyway**. A portable zip and older versions are under [Releases](https://github.com/shibeeee/Wireless-Device-Battery-Monitor/releases).

## Changes from the original

- Reads battery level and charging state from the WH-1000XM6 over Bluetooth.
- Waits long enough for the Viper V3 Pro's dongle to answer, and shows the mouse once instead of twice when you plug in the cable.
- Checks every 15 seconds instead of every 60 (about every 30 for the XM6), and every 5 minutes when the PC is idle.
- Battery notifications are off by default.
- Updates come from this repository. When there is a new version, the right-click menu shows it and installs it with one click.

## Usage

Right-click the battery text for the menu. *Start with Windows* and *Check for updates* are in there.

A blue bolt means charging, a green check means full, red means 15% or less, and a dimmed number is the last known level of a sleeping device.

If the headphones don't show up, check that they're connected to the PC and not only to your phone.

Supported devices, all the options and the known limitations are in the [guide](docs/GUIDE.md).

## Building

With [MSYS2](https://www.msys2.org/) (`mingw-w64-x86_64-gcc` and `make`):

```
make
make test
```

## Credits

BatteryHub is by [krisgfx9](https://github.com/krisgfx9) and contributors ([Ko-fi](https://ko-fi.com/krisgfx)). The icon is by [nik-txt](https://github.com/nik-txt). The WH-1000XM6 protocol comes from [SonyHeadphonesClient](https://github.com/mos9527/SonyHeadphonesClient) and [Gadgetbridge](https://codeberg.org/Freeyourgadget/Gadgetbridge). The rest are listed in the [guide](docs/GUIDE.md#credits).

[GPL-3.0 or later](LICENSE). Not affiliated with Sony or Razer.
