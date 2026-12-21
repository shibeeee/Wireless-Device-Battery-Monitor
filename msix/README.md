# Microsoft Store package (MSIX)

BatteryHub is listed in Partner Center as **"BatteryHub - Wireless Battery Monitor"** (publisher
*Krisgfx Development*). The Store package uses the same `BatteryHub.exe` as the installer and the
portable zip; the app notices it runs packaged (`src/packaged.h`) and then:

- hides the self-updater (the Store updates the app);
- turns "Start with Windows" into a link to **Settings > Apps > Startup**, where the package's
  startup task (`BatteryHubStartup`, off by default) is switched on or off.

## Build

```powershell
mingw32-make VERSION=1.1.3 CHANNEL=stable      # from Git Bash
powershell -File scripts\build-msix.ps1 -Version 1.1.3
```

This writes `dist\BatteryHub-1.1.3.msix` (version `1.1.3.0`, unsigned). Upload it in Partner Center
under **Packages**; the Store signs it. Each new submission needs a higher version.

The identity values (`-IdentityName`, `-Publisher`, `-PublisherDisplayName`) default to the Partner
Center product; they must match **Product management > Product identity** exactly.

## Local test install (optional)

Windows only installs signed packages. For a test on your own PC, sign a copy with a self-signed
certificate whose subject is exactly the publisher above, trust it under *Local Machine > Trusted
People*, then install the signed copy. Remove the certificate afterwards. The Store upload stays
unsigned.

## Assets

`msix/Assets/*.png` are rendered from `res/app.svg` with `res/make_icon.py`'s renderer.
