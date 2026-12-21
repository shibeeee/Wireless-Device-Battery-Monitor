# BatteryHub

Shows how much battery your headphones, mouse and other wireless devices have left, right on the Windows taskbar.

<a href="https://github.com/shibeeee/Wireless-Device-Battery-Monitor/releases/latest/download/BatteryHub.exe"><img src="docs/get-app.svg" alt="Download BatteryHub"></a>&nbsp;
<a href="https://github.com/shibeeee/Wireless-Device-Battery-Monitor/releases"><img src="docs/whats-new.svg" alt="See what's new"></a>

One file, nothing to install. The button always gives you the newest version. Then follow the [first steps](#first-steps).

**Unofficial.** This is a personal fork of [BatteryHub](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor) by krisgfx9. It isn't affiliated with or endorsed by the original author, Sony or Razer. It's shared as is, with no promise of support.

![Illustration of the Windows taskbar: headphones at 85% and charging, mouse at 72%](docs/taskbar.png)

## What's different from the original

- **Sony WH-1000XM6.** The battery level and charging state are read straight from the headphones over Bluetooth.
- **Razer Viper V3 Pro.** Readings through the dongle keep updating, and the mouse shows once whether it's plugged in, unplugged or asleep.
- **Checks more often.** Every 15 seconds, or about every 30 for the XM6. When you're away from the PC it slows to every 5 minutes so your devices can sleep.
- **No pop-ups.** Low-battery alerts are off unless you turn them on for a device.
- **No automatic updates.** The app never replaces itself. To update, download it again.

## What you'll see

| On the taskbar | Meaning |
|---|---|
| Blue bolt | Charging |
| Green check mark | Full and still plugged in |
| Red number | 15% or less |
| Dimmed number | Asleep, showing the last known level |

The number changes only when the battery drops by a percent, so it can stay the same for a while.

## First steps

You need Windows 10 or 11.

1. Download `BatteryHub.exe` with the button above and put it somewhere it can stay.
2. Run it. If Windows says it protected your PC, choose **More info**, then **Run anyway**. The file isn't code-signed.
3. Right-click the battery text on the taskbar for the menu. Turn on **Start with Windows** if you want it every time.

**Headphones missing?** They have to be connected to the PC over Bluetooth, not only to your phone.

To update, choose **Exit** in the menu, then replace the file with the new one. To remove it, turn off **Start with Windows**, choose **Exit** and delete the file.

## Supported devices

Mice, keyboards, headsets and controllers from Logitech, Razer, SteelSeries, Corsair, HyperX, Glorious, Sony, Xbox and many more, plus any Bluetooth device that shows a battery level in Windows. The [full list](docs/GUIDE.md#supported-devices) has every model.

## Build it yourself

Needs [MSYS2](https://www.msys2.org/) with `mingw-w64-x86_64-gcc` and `make`.

```
make         # writes BatteryHub.exe
make test    # device and protocol tests
```

Changes to the app that land on `main` are built, tested and published as a new release automatically. The [guide](docs/GUIDE.md) covers everything else: display options, battery history, the command line, languages and limitations.

## Credits and license

[GPL-3.0 or later](LICENSE). Based on BatteryHub by [krisgfx9](https://github.com/krisgfx9) and its contributors. If you like the app, [support the original author](https://ko-fi.com/krisgfx). The app icon is by [nik-txt](https://github.com/nik-txt). WH-1000XM6 support builds on [SonyHeadphonesClient](https://github.com/mos9527/SonyHeadphonesClient) and [Gadgetbridge](https://codeberg.org/Freeyourgadget/Gadgetbridge). See [all credits](docs/GUIDE.md#credits).
