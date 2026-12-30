// Which box a RetroArch playlist's games get in Flow, and its shape.
//   g++ -std=c++20 -Iprojects/sMenu/include scripts/qext/test_cases.cpp -o /tmp/tc && /tmp/tc
#include <cmath>
#include <cstdio>
#include <sl/menu/ui/Cases.hpp>
using namespace sl::menu::ui;

static int g_bad = 0;
static void Ok(bool ok, const char *what) {
    printf("%-5s %s\n", ok ? "ok" : "FAIL", what);
    g_bad += !ok;
}
static bool Is(const char *system, GameCase::Kind k, float w, float h) {
    const GameCase c = CaseForSystem(system);
    const bool ok = c.kind == k && c.w == w && c.h == h;
    if (!ok) printf("      %s: kind %d, %g x %g\n", system, c.kind, c.w, c.h);
    return ok;
}
static bool Near(float a, float b) { return std::fabs(a - b) < 0.01f; }

int main() {
    using C = GameCase;
    // RetroArch's own playlist names.
    Ok(Is("Sony - PlayStation", C::Jewel, 142, 125) && Is("Sony - PlayStation 2", C::Keep, 135, 190) &&
       Is("Sony - PlayStation 3", C::Keep, 135, 172) && Is("Sony - PlayStation Portable", C::Keep, 105, 177) &&
       Is("Sony - PlayStation Vita", C::Keep, 105, 135), "each PlayStation has its own");
    Ok(Is("Nintendo - Super Nintendo Entertainment System", C::Carton, 181, 130) &&
       Is("Nintendo - Nintendo Entertainment System", C::Carton, 127, 178) &&
       Is("Nintendo - Nintendo 64", C::Carton, 185, 130) && Is("Nintendo - Nintendo 3DS", C::Keep, 138, 125) &&
       Is("Nintendo - Nintendo DS", C::Keep, 138, 125) && Is("Nintendo - Game Boy Advance", C::Carton, 127, 127) &&
       Is("Nintendo - GameCube", C::Keep, 135, 190) && Is("Nintendo - Wii", C::Keep, 135, 190),
       "Nintendo's: the longer name wins");
    Ok(Is("Sega - Mega Drive - Genesis", C::Keep, 130, 180) && Is("Sega - Mega-CD - Sega CD", C::Jewel, 142, 125) &&
       Is("Sega - Dreamcast", C::Jewel, 142, 125) && Is("NEC - PC Engine CD - TurboGrafx-CD", C::Jewel, 142, 125) &&
       Is("Commodore - Amiga", C::Carton, 190, 235) && Is("Commodore - CD32", C::Jewel, 142, 125) &&
       Is("Commodore - 64", C::Carton, 130, 178),
       "discs and cartridges of one maker");
    bool every = true;
    for (const char *n : kBoxNames)
        if ((CaseForSystem(n).kind == C::Switch) != (n == kBoxNames[0])) { every = false; printf("      %s\n", n); }
    Ok(every, "every box on offer is one CaseForSystem knows");
    Ok(Is("PSP", C::Keep, 105, 177) && Is("ps1", C::Jewel, 142, 125) && Is("SNES", C::Carton, 181, 130) &&
       Is("My N64 games", C::Carton, 185, 130), "short names, any case, among other words");
    Ok(Is("", C::Switch, 105, 170) && Is("Ports", C::Switch, 105, 170) && Is("Friends", C::Switch, 105, 170) &&
       Is("Genesisters", C::Switch, 105, 170), "anything else keeps the Switch box, and half a word is no match");

    // Shapes.
    C us = FitCase(CaseForSystem("SNES"), 1.4f), jp = FitCase(CaseForSystem("SNES"), 0.56f);
    Ok(us.w > us.h && Near(us.w / us.h, 1.4f) && jp.w < jp.h && Near(jp.w / jp.h, 0.56f),
       "a carton takes its art's shape, lying or standing");
    C odd = FitCase(CaseForSystem("NES"), 40.0f), none = FitCase(CaseForSystem("NES"), 0.0f);
    Ok(Near(odd.w / odd.h, 1.8f) && Near(none.w / none.h, 127.0f / 178.0f), "absurd art and no art are fine");
    C lb = FitCase(CaseForSystem("Sega - Saturn"), 0.62f), cd = FitCase(CaseForSystem("Sega - Saturn"), 1.0f);
    Ok(lb.kind == C::Keep && lb.h > lb.w && cd.kind == C::Jewel, "tall art on a CD system is a long box");
    bool fits = true;
    for (const char *s : { "PS1", "PS2", "PSP", "N64", "SNES", "DOS", "Amiga", "NES", "GBA", "3DS", "Saturn", "" })
        for (float a : { 0.0f, 0.3f, 0.7f, 1.0f, 1.5f, 3.0f }) {
            const C c = FitCase(CaseForSystem(s), a);
            fits = fits && c.w <= kCaseMaxW + 0.01f && c.h <= kCaseMaxH + 0.01f && c.w > 40 && c.h > 40 && c.d > 5;
        }
    Ok(fits, "every box fits the row");
    printf(g_bad ? "%d failed\n" : "all passed\n", g_bad);
    return g_bad != 0;
}
