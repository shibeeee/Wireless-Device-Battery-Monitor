#include "../src/app_volume_model.h"

#undef NDEBUG
#include <cassert>
#include <cstdio>

using namespace app_volume;

static SessionInfo S(unsigned long pid, const wchar_t* exe, float vol, bool active = false, bool muted = false) {
    SessionInfo s;
    s.pid = pid;
    s.exePath = exe;
    s.volume = vol;
    s.active = active;
    s.muted = muted;
    return s;
}

int main() {
    // slider value <-> volume scalar
    assert(ToPercent(0.0f) == 0 && ToPercent(1.0f) == 100 && ToPercent(0.5f) == 50);
    assert(ToPercent(0.004f) == 0 && ToPercent(0.006f) == 1 && ToPercent(0.995f) == 100);
    assert(ToPercent(-1.0f) == 0 && ToPercent(2.0f) == 100 && ToPercent(std::nanf("")) == 0);
    for (int p = 0; p <= 100; p++) assert(ToPercent(ToScalar(p)) == p);
    assert(ToScalar(-5) == 0.0f && ToScalar(150) == 1.0f);

    int rem = 0;
    assert(ApplyWheel(50, 120, rem) == 52 && rem == 0);
    assert(ApplyWheel(50, -240, rem) == 46 && rem == 0);
    assert(ApplyWheel(99, 120, rem) == 100 && ApplyWheel(1, -360, rem) == 0);
    assert(ApplyWheel(50, 40, rem) == 50 && rem == 40);   // touchpad: adds up
    assert(ApplyWheel(50, 40, rem) == 50 && rem == 80);
    assert(ApplyWheel(50, 40, rem) == 52 && rem == 0);
    assert(ApplyWheel(50, -30, rem) == 50 && rem == -30);

    assert(PercentAt(10, 10, 110) == 0 && PercentAt(110, 10, 110) == 100 && PercentAt(60, 10, 110) == 50);
    assert(PercentAt(-5, 10, 110) == 0 && PercentAt(500, 10, 110) == 100 && PercentAt(5, 10, 10) == 0);

    // exe names
    assert(ExeBase(L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe") == L"chrome");
    assert(ExeBase(L"Spotify.EXE") == L"spotify" && ExeBase(L"") == L"");

    // grouping: Chrome's several processes become one entry, system sounds last, sorted by name
    {
        std::vector<SessionInfo> in;
        in.push_back(S(10, L"C:\\Chrome\\chrome.exe", 0.3f));
        in.back().description = L"Google Chrome";
        in.push_back(S(11, L"C:\\CHROME\\Chrome.exe", 0.8f, true));
        in.back().description = L"Google Chrome";
        in.push_back(S(12, L"C:\\Chrome\\chrome.exe", 1.0f, false, true));
        SessionInfo sys;
        sys.system = true;
        sys.volume = 0.6f;
        in.push_back(sys);
        in.push_back(S(20, L"C:\\Apps\\Discord.exe", 0.5f, false, true));
        in.back().description = L"Discord";
        in.push_back(S(21, L"C:\\Apps\\Discord.exe", 0.4f, false, true));
        auto apps = Group(in);
        assert(apps.size() == 3);
        assert(apps[0].name == L"Discord" && apps[0].muted && !apps[0].active && apps[0].sessions == 2);
        assert(apps[0].volume == 0.5f);  // nothing playing: the loudest session
        assert(apps[1].name == L"Google Chrome" && apps[1].sessions == 3 && apps[1].pids.size() == 3);
        assert(!apps[1].muted);              // only one of three muted
        assert(apps[1].active && apps[1].volume == 0.8f);  // the playing session's level, not the louder silent one
        assert(apps[1].exeBase == L"chrome");
        assert(apps[2].system && apps[2].key == kSystemKey && apps[2].volume == 0.6f);
    }
    // names: DisplayName beats the description, the description beats the exe name
    {
        std::vector<SessionInfo> in;
        in.push_back(S(1, L"C:\\x\\game.exe", 1));
        in.push_back(S(1, L"C:\\x\\game.exe", 1));
        in.back().description = L"Some Game";
        in.push_back(S(2, L"C:\\x\\game.exe", 1));
        in.back().displayName = L"Some Game Voice";
        in.push_back(S(3, L"C:\\y\\tool.exe", 1));
        auto apps = Group(in);
        assert(apps.size() == 2);
        assert(apps[0].name == L"Some Game Voice");
        assert(apps[1].name == L"tool");
    }

    // matching a Now Playing source to an app
    {
        std::vector<App> apps(5);
        apps[0].name = L"Google Chrome", apps[0].exeBase = L"chrome";
        apps[1].name = L"Firefox", apps[1].exeBase = L"firefox";
        apps[2].name = L"Spotify", apps[2].exeBase = L"spotify", apps[2].packageFamily = L"SpotifyAB.SpotifyMusic_zpdnekdrzrea0";
        apps[3].name = L"foobar2000", apps[3].exeBase = L"foobar2000";
        apps[4].system = true, apps[4].exeBase = L"";
        assert(MatchMedia(L"Chrome", L"Google Chrome", apps) == 0);
        assert(MatchMedia(L"Chrome._crx_abcdef", L"YouTube", apps) == 0);
        assert(MatchMedia(L"308046B0AF4A39CB", L"Firefox", apps) == 1);
        assert(MatchMedia(L"SpotifyAB.SpotifyMusic_zpdnekdrzrea0!Spotify", L"Spotify", apps) == 2);
        assert(MatchMedia(L"Spotify.exe", L"Spotify", apps) == 2);
        assert(MatchMedia(L"C:\\Program Files\\foobar2000\\foobar2000.exe", L"", apps) == 3);
        assert(MatchMedia(L"MSEdge", L"Microsoft Edge", apps) == -1);  // Edge isn't playing sound
        assert(MatchMedia(L"", L"", apps) == -1);
        assert(MatchMedia(L"Some.Unknown_abc!App", L"Spotify", apps) == 2);  // falls back to the name
        assert(MatchMedia(L"weird", L"foo bar2000", apps) == 3);            // name without spaces = exe name
        // two matches: the one playing wins
        std::vector<App> two(2);
        two[0].exeBase = L"chrome";
        two[1].exeBase = L"chrome", two[1].active = true;
        assert(MatchMedia(L"Chrome", L"", two) == 1);
    }
    assert(AumidPackageFamily(L"Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic") == L"microsoft.zunemusic_8wekyb3d8bbwe");
    assert(AumidPackageFamily(L"Chrome") == L"" && AumidPackageFamily(L"!x") == L"" && AumidPackageFamily(L"abc!x") == L"");

    // remembered volumes
    {
        std::map<std::wstring, int> saved{ { L"chrome", 40 }, { L"spotify", 100 }, { L"bad\tname", 5 } };
        auto lines = SavedToLines(saved);
        assert(lines.size() == 2);
        auto back = SavedFromLines(lines);
        assert(back.size() == 2 && back[L"chrome"] == 40 && back[L"spotify"] == 100);
        auto junk = SavedFromLines({ L"", L"x", L"\t5", L"y\t", L"z\t101", L"w\t-1", L"v\t5a", L"Discord\t7" });
        assert(junk.size() == 1 && junk[L"discord"] == 7);
        App sys;
        sys.system = true;
        assert(RememberKey(sys).empty());
        App a;
        a.exeBase = L"chrome";
        assert(RememberKey(a) == L"chrome");
    }

    {  // the mixer tray icon: glyph and redraw state
        assert(LevelGlyph(80, true) == 0xE74F && LevelGlyph(0, true) == 0xE74F);
        assert(LevelGlyph(0, false) == 0xE992 && LevelGlyph(-5, false) == 0xE992);
        assert(LevelGlyph(1, false) == 0xE993 && LevelGlyph(33, false) == 0xE993);
        assert(LevelGlyph(34, false) == 0xE994 && LevelGlyph(66, false) == 0xE994);
        assert(LevelGlyph(67, false) == 0xE995 && LevelGlyph(100, false) == 0xE995);
        assert(TrayIconState(false, 0.5f, false) == kNoDevice && TrayIconState(false, 0.5f, true) == kNoDevice);
        assert(TrayIconState(true, 0.5f, true) == kMuted);
        assert(TrayIconState(true, 0.5f, false) == 50 && TrayIconState(true, 0.0f, false) == 0);
        assert(TrayIconState(true, 1.0f, false) == 100);
        assert(TrayIconState(true, 0.504f, false) == TrayIconState(true, 0.496f, false));  // same percent: no redraw
    }

    std::printf("app_volume_test: all passed\n");
    return 0;
}
