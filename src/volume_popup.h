#pragma once
// "App volumes": a compact flyout near the tray with the default device's master volume and one row per app
// that has sound (icon, name, a 0-100 slider and a mute button), like Windows' Volume Mixer but one click
// or a shortcut away. Also a one-app version opened from the Now Playing strip's speaker button.
// Mouse (drag, click, wheel on a slider), keyboard (arrows, Page Up / Down, Home / End, Space or M to mute,
// Tab or Up / Down between rows, Esc), the taskbar's light / dark look and accent colour, per-monitor DPI.
// Closes on a click outside or Esc.
#include <windows.h>

#include <string>

namespace volume_popup {

void SetLightTheme(bool light);
// The full mixer, at the notification area's corner of the main taskbar's monitor; closes it when open.
void ToggleMixer(HINSTANCE inst);
// The same for a click on the mixer tray icon: a click that has just closed the mixer (by taking the focus) leaves it closed.
void ToggleMixerFromTray(HINSTANCE inst);
// Just the app with this app_volume key, next to `anchor` (screen rectangle); closes it when open for that app.
void ToggleApp(HINSTANCE inst, const std::wstring& key, const RECT& anchor);
void Close();
bool IsOpen();

}  // namespace volume_popup
