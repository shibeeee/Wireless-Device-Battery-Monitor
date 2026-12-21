<p align="center">
  <img src="docs/banner.png" alt="BatteryHub: headphone and mouse battery, right on your Windows taskbar" width="100%">
</p>

<p align="center">
  <a href="https://github.com/shibeeee/Wireless-Device-Battery-Monitor/releases/latest"><img src="https://img.shields.io/github/v/release/shibeeee/Wireless-Device-Battery-Monitor?style=for-the-badge&label=Download&color=0078d4" alt="Download the latest release"></a>
  <img src="https://img.shields.io/badge/Windows-10%20%7C%2011-1d242c?style=for-the-badge" alt="Windows 10 and 11">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0-1d242c?style=for-the-badge" alt="GPL-3.0 license"></a>
</p>

See how much battery your wireless headphones, mouse, keyboard and controller have left without opening any vendor software. This is a fork of [krisgfx9's BatteryHub](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor) that adds the **Sony WH-1000XM6** and makes the **Razer Viper V3 Pro** more reliable.

![The battery levels next to the clock on a real taskbar](docs/screenshot.png)

## Download

1. Get **`BatteryHub.exe`** from the [latest release](https://github.com/shibeeee/Wireless-Device-Battery-Monitor/releases/latest).
2. Run it. There is nothing to install.
3. Right-click the battery text on the taskbar for the menu. *Start with Windows* is in there.

Windows may say it protected your PC, because the file is not code-signed. Choose **More info**, then **Run anyway**.

## What this fork adds

| Change | What you get |
|---|---|
| 🎧 **Sony WH-1000XM6** | Battery level and charging state, read straight from the headphones over Bluetooth |
| 🖱 **Razer Viper V3 Pro** | Steady readings through the dongle, and one entry whether it is plugged in, unplugged or asleep |
| ⏱ **Faster updates** | Checks every 15 seconds (about every 30 for the XM6), and every 5 minutes while you are away so devices can sleep |
| 🔕 **No pop-ups** | Low-battery alerts are off unless you turn them on for a device |

## Reading the taskbar

| You see | It means |
|---|---|
| Blue ⚡ | Charging |
| Green ✓ | Fully charged and still plugged in |
| Red number | 15% or less |
| Dimmed number | Asleep, showing the last known level |

## Supported devices

Logitech, Razer, SteelSeries, Corsair, HyperX, Glorious, Sony, PlayStation and Xbox controllers, Samsung Galaxy Buds, any Bluetooth device that shows a battery level in Windows, and more. The [full list](docs/GUIDE.md#supported-devices) has every model.

**Headphones missing?** They must be connected to the PC over Bluetooth, not only to your phone.

## More

- [Full guide](docs/GUIDE.md): display options, battery history, command line, languages and limitations
- [Build it yourself](docs/GUIDE.md#build): `make` with MinGW-w64
- [Changes in each version](https://github.com/shibeeee/Wireless-Device-Battery-Monitor/releases)

## Credits

BatteryHub is made by [krisgfx9](https://github.com/krisgfx9) and its contributors. If you like the app, [support the original author](https://ko-fi.com/krisgfx). The app icon is by [nik-txt](https://github.com/nik-txt).

WH-1000XM6 support builds on the research in [SonyHeadphonesClient](https://github.com/mos9527/SonyHeadphonesClient) and [Gadgetbridge](https://codeberg.org/Freeyourgadget/Gadgetbridge). [All credits](docs/GUIDE.md#credits)

Not affiliated with Sony or Razer. Licensed under the [GNU GPL v3.0 or later](LICENSE).
