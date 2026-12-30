// Which file in music/titles plays for which game.
//   g++ -std=c++20 -Iprojects/sMenu/include scripts/qext/test_themes.cpp -o /tmp/tt && /tmp/tt
#include <cstdio>
#include <sl/menu/audio/ThemeName.hpp>
using namespace sl::menu::audio;

static int g_bad = 0;
static size_t Fit(const char *file, const char *title) { return ThemeFit(ThemeWords(file), ThemeWords(title)); }
static void Ok(bool ok, const char *what) {
    printf("%-5s %s\n", ok ? "ok" : "FAIL", what);
    g_bad += !ok;
}

int main() {
    Ok(Fit("Mario Kart 8 Deluxe", "Mario Kart\u2122 8 Deluxe") == SIZE_MAX &&
       Fit("Pokemon Violet", "Pok\u00e9mon\u2122 Violet") == SIZE_MAX &&
       Fit("The Legend of Zelda Breath of the Wild", "The Legend of Zelda\u2122: Breath of the Wild") == SIZE_MAX,
       "trademark signs and accents need not be typed");
    Ok(Fit("kirbys dream buffet", "Kirby\u2019s Dream Buffet\u2122") == SIZE_MAX &&
       Fit("Nier Automata", "NieR:Automata") == SIZE_MAX && Fit("NieRAutomata", "NieR:Automata") == SIZE_MAX,
       "nor apostrophes, colons or the spaces");
    Ok(Fit("Halo", "Halo: Combat Evolved") > 0 && Fit("Ori", "Ori and the Blind Forest") > 0 &&
       Fit("Cave", "Cave Story+") > 0, "the first words are enough, short ones too");
    Ok(!Fit("Cave", "Caveblazers") && !Fit("Story", "Cave Story+") && !Fit("Halo Infinite", "Halo"),
       "but whole words, from the start");
    Ok(Fit("Ori and the Blind Forest", "Ori and the Blind Forest: Definitive Edition") >
       Fit("Ori", "Ori and the Blind Forest: Definitive Edition"), "the longer name wins");
    Ok(Fit("\u30bc\u30eb\u30c0\u306e\u4f1d\u8aac", "\u30bc\u30eb\u30c0\u306e\u4f1d\u8aac") == SIZE_MAX, "names without Latin letters");
    Ok(!Fit("", "Halo") && !Fit("Halo", "") && !Fit("!!!", "???"), "a name of nothing fits nothing");
    printf("%s\n", g_bad ? "FAILED" : "all good");
    return g_bad != 0;
}
