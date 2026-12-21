#include "volume_popup.h"

#include "app_volume.h"
#include "i18n.h"

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <vector>

namespace {

using app_volume::ToPercent;
using app_volume::ToScalar;

constexpr UINT WM_APPVOL = WM_APP + 21;  // from app_volume: the snapshot changed
constexpr UINT_PTR kWatchTimer = 1;      // backup for click-outside when Windows kept us out of the foreground
const wchar_t* kClass = L"WirelessBatteryVolumeMixer";

HINSTANCE g_inst;
HWND g_wnd;
bool g_light;
bool g_single;           // one app (from the Now Playing strip) instead of the mixer
std::wstring g_singleKey;
RECT g_anchor{};
ULONGLONG g_closedAt;    // when it last closed, and for what: the click on the strip button that closed it
bool g_closedSingle;     // (by taking the focus away) must not open it again right away
std::wstring g_closedKey;
app_volume::Snapshot g_snap;

int g_dpi = 96;
int Px(int v) { return MulDiv(v, g_dpi, 96); }

struct Rgb { int r, g, b; };
Rgb Mix(Rgb a, Rgb b, int pctB) { return { a.r + (b.r - a.r) * pctB / 100, a.g + (b.g - a.g) * pctB / 100, a.b + (b.b - a.b) * pctB / 100 }; }
bool IsBright(Rgb c) { return 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b > 150; }

// ---- layout of the last render (window pixels), for hit testing ---------------------------------

struct Row {
    bool master = false;
    std::wstring key;  // App::key; "" for the master volume
    RECT row{}, band{}, mute{};  // the whole row, the slider's mouse band, the mute button
    int x0 = 0, x1 = 0;          // the slider's value range (thumb centre at 0 and 100)
    int pct = 0;
    bool muted = false;
};
std::vector<Row> g_rows;
RECT g_rememberBox{}, g_link{}, g_list{};
int g_scroll = 0, g_maxScroll = 0;
enum Part { kNoPart, kSlider, kMute, kRemember, kLink };
int g_hotRow = -1;
Part g_hotPart = kNoPart;
int g_dragRow = -1;
std::wstring g_dragKey;
bool g_dragMaster = false;
int g_focus = -1;          // row with the keyboard focus (drawn only after a key was used)
bool g_keyboard = false;
int g_wheelRemainder = 0;

// What the user just set, shown until Windows reports it back (so the slider doesn't jump back mid-drag).
struct Pending {
    int pct = -1, muted = -1;
    ULONGLONG until = 0;
};
std::map<std::wstring, Pending> g_pending;  // by key; "" = master

// ---- drawing ------------------------------------------------------------------------------------

double Cover(int x, int y, int x0, int y0, int w, int h, int r) {
    if (x < x0 || y < y0 || x >= x0 + w || y >= y0 + h) return 0;
    double dx = x < x0 + r ? x0 + r - (x + 0.5) : (x >= x0 + w - r ? (x + 0.5) - (x0 + w - r) : 0);
    double dy = y < y0 + r ? y0 + r - (y + 0.5) : (y >= y0 + h - r ? (y + 0.5) - (y0 + h - r) : 0);
    if (dx <= 0 || dy <= 0) return 1;
    return std::min(1.0, std::max(0.0, r - std::sqrt(dx * dx + dy * dy) + 0.5));
}

struct Canvas {
    int w, h;
    int clipTop = 0, clipBottom = 1 << 30;  // rows outside are not drawn (the scrolled app list)
    std::vector<uint32_t> px;               // premultiplied BGRA
    Canvas(int w_, int h_) : w(w_), h(h_), px((size_t)w_ * h_, 0) {}
    void Over(int x, int y, double b, double g, double r, double a) {
        if (x < 0 || y < 0 || x >= w || y >= h || y < clipTop || y >= clipBottom || a <= 0) return;
        uint32_t& p = px[(size_t)y * w + x];
        double k = 1 - a / 255.0;
        int nb = (int)std::lround(b + (p & 0xFF) * k), ng = (int)std::lround(g + ((p >> 8) & 0xFF) * k);
        int nr = (int)std::lround(r + ((p >> 16) & 0xFF) * k), na = (int)std::lround(a + (p >> 24) * k);
        p = (uint32_t)std::min(na, 255) << 24 | (uint32_t)std::min(nr, 255) << 16 | (uint32_t)std::min(ng, 255) << 8 | (uint32_t)std::min(nb, 255);
    }
    void Blend(int x, int y, Rgb c, double a) {
        a = std::min(a, 1.0) * 255;
        Over(x, y, c.b * a / 255, c.g * a / 255, c.r * a / 255, a);
    }
    void Round(int x0, int y0, int rw, int rh, int r, Rgb c, double a) {
        for (int y = std::max(0, y0); y < std::min(h, y0 + rh); y++)
            for (int x = std::max(0, x0); x < std::min(w, x0 + rw); x++) Blend(x, y, c, a * Cover(x, y, x0, y0, rw, rh, r));
    }
    void Disc(double cx, double cy, double r, Rgb c, double a) {
        for (int y = (int)(cy - r - 1); y <= (int)(cy + r + 1); y++)
            for (int x = (int)(cx - r - 1); x <= (int)(cx + r + 1); x++) {
                double d = std::hypot(x + 0.5 - cx, y + 0.5 - cy);
                double cov = std::min(1.0, std::max(0.0, r - d + 0.5));
                if (cov > 0) Blend(x, y, c, a * cov);
            }
    }
    void Ring(int x0, int y0, int rw, int rh, int r, int t, Rgb c, double a) {  // outline, t pixels wide
        for (int y = std::max(0, y0); y < std::min(h, y0 + rh); y++)
            for (int x = std::max(0, x0); x < std::min(w, x0 + rw); x++) {
                double outer = Cover(x, y, x0, y0, rw, rh, r), inner = Cover(x, y, x0 + t, y0 + t, rw - 2 * t, rh - 2 * t, std::max(0, r - t));
                if (outer > inner) Blend(x, y, c, a * (outer - inner));
            }
    }
};

HFONT MakeFont(int px, int weight, const wchar_t* face, const wchar_t* fallback) {
    for (const wchar_t* f : { face, fallback }) {
        HFONT h = CreateFontW(-px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                              DEFAULT_PITCH, f);
        HDC dc = CreateCompatibleDC(nullptr);
        HGDIOBJ o = SelectObject(dc, h);
        wchar_t got[LF_FACESIZE] = {};
        GetTextFaceW(dc, LF_FACESIZE, got);
        SelectObject(dc, o);
        DeleteDC(dc);
        if (!_wcsicmp(got, f) || f == fallback) return h;
        DeleteObject(h);
    }
    return nullptr;
}

int TextWidth(HFONT f, const std::wstring& s) {
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ o = SelectObject(dc, f);
    SIZE sz{};
    GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &sz);
    SelectObject(dc, o);
    DeleteDC(dc);
    return sz.cx;
}

// Text in `c` laid out by DrawTextW in `r`: rendered white on black as a coverage mask, then blended.
void Text(Canvas& cv, const std::wstring& s, HFONT f, Rgb c, RECT r, UINT flags) {
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0 || s.empty()) return;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) { DeleteDC(dc); return; }
    HGDIOBJ ob = SelectObject(dc, bmp), of = SelectObject(dc, f);
    memset(bits, 0, (size_t)w * h * 4);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT local{ 0, 0, w, h };
    DrawTextW(dc, s.c_str(), (int)s.size(), &local, flags | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    GdiFlush();
    const auto* p = static_cast<const uint32_t*>(bits);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t v = p[(size_t)y * w + x];
            int cov = std::max({ (int)(v & 0xFF), (int)((v >> 8) & 0xFF), (int)((v >> 16) & 0xFF) });
            if (cov) cv.Blend(r.left + x, r.top + y, c, cov / 255.0);
        }
    SelectObject(dc, of);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
}

// ---- app icons ----------------------------------------------------------------------------------

struct Icon {
    int size = 0;
    std::vector<uint32_t> px;  // premultiplied BGRA, size x size; empty = none found (a glyph is drawn)
};
std::map<std::wstring, Icon> g_icons;  // by app key

std::vector<uint32_t> IconPixels(HICON icon, int size) {
    std::vector<uint32_t> out;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp) {
        HGDIOBJ o = SelectObject(dc, bmp);
        // Drawn twice, on black and on white: the difference gives the alpha, also for icons without an alpha channel.
        std::vector<uint32_t> black((size_t)size * size), white((size_t)size * size);
        for (int pass = 0; pass < 2; pass++) {
            memset(bits, pass ? 0xFF : 0x00, (size_t)size * size * 4);
            DrawIconEx(dc, 0, 0, icon, size, size, 0, nullptr, DI_NORMAL);
            GdiFlush();
            memcpy(pass ? white.data() : black.data(), bits, (size_t)size * size * 4);
        }
        out.resize((size_t)size * size);
        for (size_t i = 0; i < out.size(); i++) {
            int a = 255 - std::min(255, std::max(0, (int)((white[i] >> 8) & 0xFF) - (int)((black[i] >> 8) & 0xFF)));
            uint32_t b = black[i];  // on black, the colour is already premultiplied by alpha
            int r = std::min(a, (int)((b >> 16) & 0xFF)), g = std::min(a, (int)((b >> 8) & 0xFF)), bl = std::min(a, (int)(b & 0xFF));
            out[i] = (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)bl;
        }
        SelectObject(dc, o);
        DeleteObject(bmp);
    }
    DeleteDC(dc);
    return out;
}

// "@%SystemRoot%\System32\AudioSrv.Dll,-203" / "C:\x\app.exe,0" / "C:\x\app.exe" -> file and index.
void ParseIconPath(std::wstring s, std::wstring& file, int& index) {
    index = 0;
    if (!s.empty() && s[0] == L'@') s.erase(0, 1);
    size_t comma = s.rfind(L',');
    if (comma != std::wstring::npos && comma + 1 < s.size()) {
        wchar_t* end = nullptr;
        long v = wcstol(s.c_str() + comma + 1, &end, 10);
        if (end && !*end) {
            index = (int)v;
            s.erase(comma);
        }
    }
    wchar_t buf[MAX_PATH * 2];
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), buf, ARRAYSIZE(buf));
    file = n && n <= ARRAYSIZE(buf) ? buf : s;
}

const Icon& IconFor(const app_volume::App& a, int size) {
    Icon& ic = g_icons[a.key];
    if (ic.size == size) return ic;
    ic.size = size;
    ic.px.clear();
    std::vector<std::pair<std::wstring, int>> sources;
    for (const std::wstring& src : { a.iconPath, a.exePath }) {
        if (src.empty()) continue;
        std::wstring file;
        int index;
        ParseIconPath(src, file, index);
        sources.push_back({ file, index });
    }
    for (auto& s : sources) {
        HICON big = nullptr;
        if (SUCCEEDED(SHDefExtractIconW(s.first.c_str(), s.second, 0, &big, nullptr, (UINT)MAKELONG(size, size))) && big) {
            ic.px = IconPixels(big, size);
            DestroyIcon(big);
            if (!ic.px.empty()) break;
        }
    }
    return ic;
}

// ---- colours ------------------------------------------------------------------------------------

// The taskbar's colour while "Show accent colour on Start and taskbar" is on (as the hover card does).
bool TaskbarAccent(Rgb& c) {
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"ColorPrevalence",
                     RRF_RT_REG_DWORD, nullptr, &v, &sz) != ERROR_SUCCESS || !v)
        return false;
    const wchar_t* accent = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";
    sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, accent, L"StartColorMenu", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS) {
        c = { GetRValue(v), GetGValue(v), GetBValue(v) };
        return true;
    }
    BYTE pal[32]{};
    sz = sizeof(pal);
    if (RegGetValueW(HKEY_CURRENT_USER, accent, L"AccentPalette", RRF_RT_REG_BINARY, nullptr, pal, &sz) == ERROR_SUCCESS && sz >= 20) {
        c = { pal[16], pal[17], pal[18] };
        return true;
    }
    return false;
}

// The Windows accent colour in the shade its own sliders use: a light one on dark, a dark one on light.
Rgb SliderAccent(bool light) {
    BYTE pal[32]{};
    DWORD sz = sizeof(pal);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentPalette", RRF_RT_REG_BINARY,
                     nullptr, pal, &sz) == ERROR_SUCCESS && sz >= 32) {
        int i = light ? 4 : 1;  // SystemAccentColorDark1 / SystemAccentColorLight2
        return { pal[i * 4], pal[i * 4 + 1], pal[i * 4 + 2] };
    }
    return light ? Rgb{ 0, 95, 184 } : Rgb{ 153, 235, 255 };
}

// ---- where it goes ------------------------------------------------------------------------------

int MonitorDpi(HMONITOR mon) {
    using Fn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static Fn fn = shcore ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor"))) : nullptr;
    UINT x = 96, y = 96;
    if (!fn || FAILED(fn(mon, 0, &x, &y)) || !x) x = 96;
    return (int)x;
}

// The monitor of the main taskbar and which edge the taskbar is on.
HMONITOR TaskbarMonitor(UINT& edge) {
    APPBARDATA ab{ sizeof(ab) };
    edge = ABE_BOTTOM;
    if (SHAppBarMessage(ABM_GETTASKBARPOS, &ab)) {
        edge = ab.uEdge;
        return MonitorFromRect(&ab.rc, MONITOR_DEFAULTTOPRIMARY);
    }
    POINT origin{ 0, 0 };
    return MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
}

// ---- values -------------------------------------------------------------------------------------

void Shown(const std::wstring& key, int snapPct, bool snapMuted, int& pct, bool& muted) {
    pct = snapPct;
    muted = snapMuted;
    auto it = g_pending.find(key);
    if (it == g_pending.end()) return;
    if (GetTickCount64() > it->second.until && g_dragRow < 0) {
        g_pending.erase(it);
        return;
    }
    if (it->second.pct >= 0) pct = it->second.pct;
    if (it->second.muted >= 0) muted = it->second.muted != 0;
}

void SetPct(const Row& r, int pct) {
    pct = std::min(100, std::max(0, pct));
    Pending& p = g_pending[r.key];
    p.pct = pct;
    p.until = GetTickCount64() + 1500;
    if (r.master) app_volume::SetMasterVolume(ToScalar(pct));
    else app_volume::SetVolume(r.key, ToScalar(pct));
}

void FlipMute(const Row& r) {
    bool m = !r.muted;
    Pending& p = g_pending[r.key];
    p.muted = m ? 1 : 0;
    p.until = GetTickCount64() + 1500;
    if (r.master) app_volume::SetMasterMute(m);
    else app_volume::SetMute(r.key, m);
}

using app_volume::LevelGlyph;

void Render();

void Close() {
    if (!g_wnd || !IsWindowVisible(g_wnd)) return;
    if (GetCapture() == g_wnd) ReleaseCapture();
    KillTimer(g_wnd, kWatchTimer);
    ShowWindow(g_wnd, SW_HIDE);
    app_volume::Unsubscribe(g_wnd);
    g_closedAt = GetTickCount64();
    g_closedSingle = g_single;
    g_closedKey = g_singleKey;
    g_dragRow = g_hotRow = g_focus = -1;
    g_hotPart = kNoPart;
    g_keyboard = false;
    g_pending.clear();
}

void Render() {
    if (!g_wnd || !IsWindowVisible(g_wnd)) return;
    g_snap = app_volume::Get();

    UINT edge = ABE_BOTTOM;
    HMONITOR mon = g_single ? MonitorFromRect(&g_anchor, MONITOR_DEFAULTTONEAREST) : TaskbarMonitor(edge);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    g_dpi = MonitorDpi(mon);

    // The one app: gone (its sessions ended) -> close.
    std::vector<const app_volume::App*> apps;
    for (const auto& a : g_snap.apps)
        if (!g_single || a.key == g_singleKey) apps.push_back(&a);
    if (g_single && g_snap.ready && apps.empty()) { Close(); return; }

    Rgb accentBg;
    const bool accented = TaskbarAccent(accentBg);
    const bool light = accented ? IsBright(accentBg) : g_light;
    const Rgb fg = light ? Rgb{ 27, 27, 27 } : Rgb{ 242, 242, 242 };
    const Rgb bg = accented ? accentBg : light ? Rgb{ 249, 249, 249 } : Rgb{ 44, 44, 44 };
    const Rgb border = accented ? Mix(accentBg, fg, 22) : light ? Rgb{ 222, 222, 222 } : Rgb{ 66, 66, 66 };
    const Rgb sub = accented ? Mix(fg, accentBg, 30) : light ? Rgb{ 96, 96, 96 } : Rgb{ 170, 170, 170 };
    const Rgb plate = light ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 };
    const Rgb fill = accented ? fg : SliderAccent(light);
    const Rgb thumb = accented ? Mix(bg, fg, 12) : light ? Rgb{ 255, 255, 255 } : Rgb{ 69, 69, 69 };
    const Rgb onFill = IsBright(fill) ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 };

    HFONT icons = MakeFont(Px(16), FW_NORMAL, L"Segoe Fluent Icons", L"Segoe MDL2 Assets");
    HFONT bigIcons = MakeFont(Px(20), FW_NORMAL, L"Segoe Fluent Icons", L"Segoe MDL2 Assets");
    HFONT tiny = MakeFont(Px(10), FW_NORMAL, L"Segoe Fluent Icons", L"Segoe MDL2 Assets");
    HFONT name = MakeFont(Px(13), FW_NORMAL, L"Segoe UI Variable Text", L"Segoe UI");
    HFONT body = MakeFont(Px(12), FW_NORMAL, L"Segoe UI Variable Text", L"Segoe UI");
    HFONT title = MakeFont(Px(14), FW_SEMIBOLD, L"Segoe UI Variable Text", L"Segoe UI");

    // Layout
    const int W = Px(g_single ? 320 : 360), rowH = Px(56), gap = Px(12);
    const int headerH = g_single ? 0 : Px(40), footerH = g_single ? 0 : Px(44), sepH = g_single ? 0 : Px(9);
    const int masterH = g_single ? 0 : rowH;
    const int emptyH = Px(44);
    const int listFull = apps.empty() ? emptyH : (int)apps.size() * rowH;
    const int edgeH = g_single ? Px(4) : 0;
    const int maxH = (mi.rcWork.bottom - mi.rcWork.top) - 2 * gap;
    const int fixedH = edgeH * 2 + headerH + masterH + sepH + footerH;
    const int listH = std::max(std::min(listFull, rowH), std::min(listFull, maxH - fixedH));
    const int H = fixedH + listH;
    g_maxScroll = std::max(0, listFull - listH);
    g_scroll = std::min(std::max(0, g_scroll), g_maxScroll);

    Canvas cv(W, H);
    cv.Round(0, 0, W, H, Px(8), border, 1);
    cv.Round(1, 1, W - 2, H - 2, Px(8) - 1, bg, 1);

    g_rows.clear();
    auto drawRow = [&](Row r, int y, const app_volume::App* app) {
        const int iconSz = Px(24), muteSz = Px(36), thumbR = Px(10);
        r.row = RECT{ Px(4), y, W - Px(4), y + rowH };
        const int iconX = Px(14), iconY = y + (rowH - iconSz) / 2, textX = iconX + iconSz + Px(12);
        r.mute = RECT{ W - Px(10) - muteSz, y + (rowH - muteSz) / 2, W - Px(10), y + (rowH - muteSz) / 2 + muteSz };
        const int right = r.mute.left - Px(6);
        const int cy = y + Px(37);
        r.x0 = textX + thumbR;
        r.x1 = right - thumbR;
        r.band = RECT{ textX, cy - Px(12), right, cy + Px(12) };
        const int idx = (int)g_rows.size();
        const bool hot = g_hotRow == idx, dragging = g_dragRow == idx;

        if (g_keyboard && g_focus == idx) cv.Ring(r.row.left, r.row.top + Px(2), r.row.right - r.row.left, rowH - Px(4), Px(6), Px(2), fg, 0.9);
        // icon
        if (r.master) {
            Text(cv, std::wstring(1, (wchar_t)0xE7F5), bigIcons, fg, RECT{ iconX - Px(4), iconY - Px(4), iconX + iconSz + Px(4), iconY + iconSz + Px(4) },
                 DT_CENTER | DT_VCENTER);  // Speakers
        } else {
            const Icon& ic = IconFor(*app, iconSz);
            if (!ic.px.empty()) {
                for (int yy = 0; yy < iconSz; yy++)
                    for (int xx = 0; xx < iconSz; xx++) {
                        uint32_t p = ic.px[(size_t)yy * iconSz + xx];
                        cv.Over(iconX + xx, iconY + yy, p & 0xFF, (p >> 8) & 0xFF, (p >> 16) & 0xFF, p >> 24);
                    }
            } else {
                Text(cv, std::wstring(1, app->system ? (wchar_t)0xE7F3 : (wchar_t)0xECAA), bigIcons, sub,  // Volume (system) / AppIconDefault
                     RECT{ iconX - Px(4), iconY - Px(4), iconX + iconSz + Px(4), iconY + iconSz + Px(4) }, DT_CENTER | DT_VCENTER);
            }
        }
        // name and level
        std::wstring label = r.master ? (g_snap.deviceName.empty() ? std::wstring(T(L"Volume")) : g_snap.deviceName)
                             : app->system ? std::wstring(T(L"System sounds"))
                             : app->name.empty() ? std::wstring(T(L"Unknown app")) : app->name;
        std::wstring pctText = std::to_wstring(r.pct);
        const int pctW = TextWidth(body, L"100") + Px(2);
        Text(cv, label, name, fg, RECT{ textX, y + Px(8), right - pctW - Px(8), y + Px(26) }, DT_LEFT | DT_VCENTER);
        Text(cv, pctText, body, sub, RECT{ right - pctW, y + Px(8), right, y + Px(26) }, DT_RIGHT | DT_VCENTER);
        // slider: the filled part in the accent colour, the rest as a thin track; the thumb is a dot in a ring
        const int th = Px(4);
        const int tx = r.x0 + (int)std::lround((r.x1 - r.x0) * r.pct / 100.0);
        const Rgb on = r.muted ? sub : fill;
        cv.Round(r.x0 - th / 2, cy - th / 2, r.x1 - r.x0 + th, th, th / 2, plate, light ? 0.45 : 0.55);
        if (tx > r.x0) cv.Round(r.x0 - th / 2, cy - th / 2, tx - r.x0 + th, th, th / 2, on, 1);
        cv.Disc(tx + 0.5, cy + 0.0, thumbR, plate, light ? 0.10 : 0.12);
        cv.Disc(tx + 0.5, cy + 0.0, thumbR - 1, thumb, 1);
        double dot = dragging ? Px(5) : (hot && g_hotPart == kSlider) ? Px(7) : Px(6);
        cv.Disc(tx + 0.5, cy + 0.0, dot, on, 1);
        // mute button
        if (hot && g_hotPart == kMute) cv.Round(r.mute.left, r.mute.top, muteSz, muteSz, Px(4), plate, light ? 0.06 : 0.08);
        Text(cv, std::wstring(1, LevelGlyph(r.pct, r.muted)), icons, r.muted ? sub : fg, r.mute, DT_CENTER | DT_VCENTER);
        g_rows.push_back(r);
    };

    int y = edgeH;
    if (!g_single) {
        Text(cv, T(L"App volumes"), title, fg, RECT{ Px(16), y, W - Px(16), y + headerH }, DT_LEFT | DT_VCENTER);
        y += headerH;
        Row m;
        m.master = true;
        Shown(L"", ToPercent(g_snap.masterVolume), g_snap.masterMuted, m.pct, m.muted);
        if (g_snap.masterPresent) drawRow(m, y, nullptr);
        else Text(cv, T(L"No playback device found"), body, sub, RECT{ Px(16), y, W - Px(16), y + masterH }, DT_LEFT | DT_VCENTER);
        y += masterH;
        cv.Round(Px(12), y + Px(4), W - Px(24), 1, 0, border, 1);
        y += sepH;
    }
    g_list = RECT{ 0, y, W, y + listH };
    cv.clipTop = y;
    cv.clipBottom = y + listH;
    if (apps.empty()) {
        Text(cv, g_snap.ready ? T(L"No apps are playing sound") : L"", body, sub, RECT{ Px(16), y, W - Px(16), y + emptyH }, DT_LEFT | DT_VCENTER);
    } else {
        int ry = y - g_scroll;
        for (const auto* a : apps) {
            Row r;
            r.key = a->key;
            Shown(a->key, ToPercent(a->volume), a->muted, r.pct, r.muted);
            if (ry + rowH > y && ry < y + listH) drawRow(r, ry, a);
            ry += rowH;
        }
    }
    cv.clipTop = 0;
    cv.clipBottom = 1 << 30;
    y += listH;
    if (g_maxScroll > 0) {  // a thin scroll indicator
        int barH = std::max(Px(16), listH * listH / listFull), barY = g_list.top + (listH - barH) * g_scroll / g_maxScroll;
        cv.Round(W - Px(5), barY, Px(2), barH, Px(1), plate, 0.35);
    }
    g_rememberBox = g_link = RECT{};
    if (!g_single) {
        cv.Round(Px(12), y, W - Px(24), 1, 0, border, 1);
        // "Remember app volumes" check box
        const bool on = app_volume::Remember();
        const int box = Px(18), bx = Px(16), by = y + (footerH - box) / 2;
        std::wstring rem = T(L"Remember app volumes");
        const int remW = TextWidth(body, rem);
        g_rememberBox = RECT{ bx - Px(4), y + Px(6), bx + box + Px(8) + remW + Px(4), y + footerH - Px(6) };
        if (g_hotPart == kRemember) cv.Round(g_rememberBox.left, g_rememberBox.top, g_rememberBox.right - g_rememberBox.left,
                                             g_rememberBox.bottom - g_rememberBox.top, Px(4), plate, light ? 0.05 : 0.07);
        if (on) {
            cv.Round(bx, by, box, box, Px(4), fill, 1);
            Text(cv, std::wstring(1, (wchar_t)0xE73E), tiny, onFill, RECT{ bx, by, bx + box, by + box }, DT_CENTER | DT_VCENTER);  // CheckMark
        } else {
            cv.Round(bx, by, box, box, Px(4), sub, 1);
            cv.Round(bx + 1, by + 1, box - 2, box - 2, Px(4) - 1, bg, 1);
        }
        Text(cv, rem, body, fg, RECT{ bx + box + Px(8), y, bx + box + Px(8) + remW + Px(2), y + footerH }, DT_LEFT | DT_VCENTER);
        // "Volume mixer" opens Windows' own mixer
        std::wstring mixer = T(L"Volume mixer");
        const int mixW = TextWidth(body, mixer) + Px(6) + Px(12);
        g_link = RECT{ W - Px(12) - mixW - Px(8), y + Px(6), W - Px(12), y + footerH - Px(6) };
        if (g_hotPart == kLink) cv.Round(g_link.left, g_link.top, g_link.right - g_link.left, g_link.bottom - g_link.top, Px(4), plate, light ? 0.05 : 0.07);
        const Rgb linkC = accented ? fg : fill;
        Text(cv, mixer, body, linkC, RECT{ g_link.left + Px(4), y, g_link.right - Px(4) - Px(18), y + footerH }, DT_RIGHT | DT_VCENTER);
        Text(cv, std::wstring(1, (wchar_t)0xE8A7), tiny, linkC, RECT{ g_link.right - Px(4) - Px(14), y, g_link.right - Px(4), y + footerH },
             DT_CENTER | DT_VCENTER);  // OpenInNewWindow
    }
    for (HFONT f : { icons, bigIcons, tiny, name, body, title }) DeleteObject(f);

    // Position: at the clock's corner of the work area (beside / above / below the taskbar), or by the anchor.
    const RECT& work = mi.rcWork;
    int x, top;
    if (g_single && (g_anchor.right <= work.left || g_anchor.left >= work.right)) {
        // a button on a left / right taskbar: beside the taskbar, level with the button
        x = g_anchor.right <= work.left ? work.left + Px(8) : work.right - Px(8) - W;
        top = (g_anchor.top + g_anchor.bottom) / 2 - H / 2;
    } else if (g_single) {
        x = (g_anchor.left + g_anchor.right) / 2 - W / 2;
        bool below = (g_anchor.top + g_anchor.bottom) / 2 < (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2;
        top = below ? g_anchor.bottom + Px(8) : g_anchor.top - Px(8) - H;
    } else {
        x = edge == ABE_LEFT ? work.left + gap : work.right - gap - W;
        top = edge == ABE_TOP ? work.top + gap : work.bottom - gap - H;
    }
    x = std::max((int)mi.rcMonitor.left + Px(4), std::min(x, (int)mi.rcMonitor.right - Px(4) - W));
    top = std::max((int)mi.rcMonitor.top + Px(4), std::min(top, (int)mi.rcMonitor.bottom - Px(4) - H));

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp) {
        memcpy(bits, cv.px.data(), (size_t)W * H * 4);
        HGDIOBJ ob = SelectObject(mem, bmp);
        SIZE sz{ W, H };
        POINT src{ 0, 0 }, dst{ x, top };
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(g_wnd, screen, &dst, &sz, mem, &src, 0, &bf, ULW_ALPHA);
        SelectObject(mem, ob);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

// ---- input --------------------------------------------------------------------------------------

int RowAt(POINT p) {
    for (size_t i = 0; i < g_rows.size(); i++) {
        if (!g_rows[i].master && (p.y < g_list.top || p.y >= g_list.bottom)) continue;
        if (PtInRect(&g_rows[i].row, p)) return (int)i;
    }
    return -1;
}

Part PartAt(POINT p, int row) {
    if (PtInRect(&g_rememberBox, p)) return kRemember;
    if (PtInRect(&g_link, p)) return kLink;
    if (row < 0) return kNoPart;
    if (PtInRect(&g_rows[(size_t)row].mute, p)) return kMute;
    if (PtInRect(&g_rows[(size_t)row].band, p)) return kSlider;
    return kNoPart;
}

void DragTo(int x) {
    if (g_dragRow < 0 || g_dragRow >= (int)g_rows.size()) return;
    Row& r = g_rows[(size_t)g_dragRow];
    if (r.key != g_dragKey || r.master != g_dragMaster) return;  // the list changed under the mouse
    int pct = app_volume::PercentAt(x, r.x0, r.x1);
    if (pct != r.pct) {
        SetPct(r, pct);
        Render();
    }
}

// The row the keyboard works on: the focused one, else the first.
int KeyRow() {
    if (g_rows.empty()) return -1;
    if (g_focus < 0 || g_focus >= (int)g_rows.size()) g_focus = 0;
    return g_focus;
}

// Keeps the focused app row in view.
void ScrollToFocus() {
    if (g_focus < 0 || g_focus >= (int)g_rows.size() || g_rows[(size_t)g_focus].master) return;
    const RECT& r = g_rows[(size_t)g_focus].row;
    if (r.top < g_list.top) g_scroll -= g_list.top - r.top;
    else if (r.bottom > g_list.bottom) g_scroll += r.bottom - g_list.bottom;
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) Close();
            return 0;
        case WM_APPVOL:
            Render();
            return 0;
        case WM_DPICHANGED:
        case WM_DISPLAYCHANGE:
        case WM_SETTINGCHANGE:
            Render();
            return 0;
        case WM_TIMER:
            if (wp == kWatchTimer && GetForegroundWindow() != h) {
                // Windows can refuse us the foreground (then no WA_INACTIVE comes): close on a click elsewhere.
                POINT p;
                GetCursorPos(&p);
                RECT wr;
                GetWindowRect(h, &wr);
                bool down = (GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
                if (down && !PtInRect(&wr, p) && GetCapture() != h) Close();
            }
            return 0;
        case WM_MOUSEMOVE: {
            POINT p{ (short)LOWORD(lp), (short)HIWORD(lp) };
            if (g_dragRow >= 0) { DragTo(p.x); return 0; }
            int row = RowAt(p);
            Part part = PartAt(p, row);
            if (row != g_hotRow || part != g_hotPart) {
                g_hotRow = row;
                g_hotPart = part;
                Render();
            }
            TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE, h, 0 };
            TrackMouseEvent(&t);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_dragRow < 0 && (g_hotRow != -1 || g_hotPart != kNoPart)) {
                g_hotRow = -1;
                g_hotPart = kNoPart;
                Render();
            }
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && g_hotPart == kLink) {
                SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32649)));  // IDC_HAND
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN: {
            POINT p{ (short)LOWORD(lp), (short)HIWORD(lp) };
            int row = RowAt(p);
            Part part = PartAt(p, row);
            g_keyboard = false;
            if (part == kSlider) {
                g_dragRow = row;
                g_dragKey = g_rows[(size_t)row].key;
                g_dragMaster = g_rows[(size_t)row].master;
                g_focus = row;
                SetCapture(h);
                DragTo(p.x);
                Render();
            } else if (part == kMute) {
                g_focus = row;
                FlipMute(g_rows[(size_t)row]);
                Render();
            } else if (part == kRemember) {
                app_volume::SetRemember(!app_volume::Remember());
                Render();
            } else if (part == kLink) {
                Close();
                ShellExecuteW(nullptr, L"open", L"ms-settings:apps-volume", nullptr, nullptr, SW_SHOWNORMAL);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            bool dragging = g_dragRow >= 0;  // read first: ReleaseCapture sends WM_CAPTURECHANGED
            if (dragging) DragTo((short)LOWORD(lp));
            g_dragRow = -1;
            if (GetCapture() == h) ReleaseCapture();
            if (dragging) Render();
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (g_dragRow >= 0) {
                g_dragRow = -1;
                Render();
            }
            return 0;
        case WM_MOUSEWHEEL: {
            POINT p{ (short)LOWORD(lp), (short)HIWORD(lp) };
            ScreenToClient(h, &p);
            int row = RowAt(p);
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            bool overSlider = row >= 0 && (PartAt(p, row) == kSlider || PartAt(p, row) == kMute || g_maxScroll == 0);
            if (overSlider) {
                const Row& r = g_rows[(size_t)row];
                int pct = app_volume::ApplyWheel(r.pct, delta, g_wheelRemainder);
                if (pct != r.pct) SetPct(r, pct);
            } else if (g_maxScroll > 0) {
                g_scroll -= delta * Px(56) / 120 / 2;
            }
            Render();
            return 0;
        }
        case WM_KEYDOWN: {
            const bool shift = GetKeyState(VK_SHIFT) < 0;
            if (wp == VK_ESCAPE) { Close(); return 0; }
            // Only the keys it uses: the rest (volume and media keys among them) go on to Windows.
            static const WPARAM used[] = { VK_UP, VK_DOWN, VK_TAB, VK_LEFT, VK_RIGHT, VK_PRIOR, VK_NEXT, VK_HOME, VK_END, VK_SPACE, VK_RETURN, 'M' };
            if (std::find(std::begin(used), std::end(used), wp) == std::end(used)) break;
            int row = KeyRow();
            g_keyboard = true;
            if (row < 0) return 0;
            const Row r = g_rows[(size_t)row];
            int n = (int)g_rows.size();
            switch (wp) {
                case VK_UP: g_focus = (row + n - 1) % n; break;
                case VK_DOWN: g_focus = (row + 1) % n; break;
                case VK_TAB: g_focus = shift ? (row + n - 1) % n : (row + 1) % n; break;
                case VK_LEFT: SetPct(r, r.pct - 1); break;
                case VK_RIGHT: SetPct(r, r.pct + 1); break;
                case VK_PRIOR: SetPct(r, r.pct + 10); break;
                case VK_NEXT: SetPct(r, r.pct - 10); break;
                case VK_HOME: SetPct(r, 0); break;
                case VK_END: SetPct(r, 100); break;
                case VK_SPACE:
                case VK_RETURN:
                case 'M': FlipMute(r); break;
                default: break;
            }
            Render();
            ScrollToFocus();
            Render();
            return 0;
        }
        case WM_MOUSEACTIVATE:
            return MA_ACTIVATE;
        case WM_CLOSE:
            Close();
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

bool EnsureWindow(HINSTANCE inst) {
    if (g_wnd) return true;
    g_inst = inst;
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    g_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kClass, L"App volumes", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                            inst, nullptr);
    return g_wnd != nullptr;
}

void Open(HINSTANCE inst, bool single, const std::wstring& key, const RECT& anchor) {
    if (!EnsureWindow(inst)) return;
    Close();
    g_single = single;
    g_singleKey = key;
    g_anchor = anchor;
    g_scroll = 0;
    g_wheelRemainder = 0;
    app_volume::Subscribe(g_wnd, WM_APPVOL);
    // Shown at once (with what is known so far); the snapshot fills in through WM_APPVOL.
    ShowWindow(g_wnd, SW_SHOW);
    Render();
    SetForegroundWindow(g_wnd);
    SetFocus(g_wnd);
    SetTimer(g_wnd, kWatchTimer, 100, nullptr);
}

}  // namespace

namespace volume_popup {

void SetLightTheme(bool light) {
    if (g_light == light) return;
    g_light = light;
    Render();
}

void ToggleMixer(HINSTANCE inst) {
    if (IsOpen() && !g_single) { Close(); return; }
    Open(inst, false, L"", RECT{});
}

void ToggleMixerFromTray(HINSTANCE inst) {
    if (IsOpen() && !g_single) { Close(); return; }
    // The click on the tray icon took the focus away and closed the mixer a moment ago: leave it closed.
    if (!IsOpen() && !g_closedSingle && GetTickCount64() - g_closedAt < 400) return;
    Open(inst, false, L"", RECT{});
}

void ToggleApp(HINSTANCE inst, const std::wstring& key, const RECT& anchor) {
    if (IsOpen() && g_single && g_singleKey == key) { Close(); return; }
    // The click on the button that opened it took the focus away and closed it a moment ago: leave it closed.
    if (!IsOpen() && g_closedSingle && g_closedKey == key && GetTickCount64() - g_closedAt < 400) return;
    Open(inst, true, key, anchor);
}

void Close() { ::Close(); }

bool IsOpen() { return g_wnd && IsWindowVisible(g_wnd); }

}  // namespace volume_popup
