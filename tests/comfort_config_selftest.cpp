// The comfort words (src/comfort/ComfortConfig.h, docs/COMFORT.md). Run: build\\bin\\comfort_config_selftest.exe
#include <cstdio>

#include "comfort/ComfortConfig.h"

using namespace rv::comfort;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    g_failures += ok ? 0 : 1;
}
}  // namespace

int main() {
    const ConfigParse none = ParseConfig("");
    Check(none.config.on && !none.config.vignette && none.config.around == Around::None && !none.config.snap && !none.config.steady && none.errors.empty(),
          "an empty file changes nothing");
    const ConfigParse all = ParseConfig("\xEF\xBB\xBF" "vignette Medium\r\nshape=sides # a word\nnarrow 12\naround visor\nclear 0.3\ncrosses moving\nhorizon always\nsnap 45\nblink on\nturnspeed 0.8\n"
                                        "steady on\nrumble 0.7");
    const Config& c = all.config;
    Check(all.errors.empty() && c.vignette == 2 && c.shape == Shape::Sides && c.narrow == 12 && c.around == Around::Visor && c.aroundLight == 0.3f && c.crosses == 1 && c.horizon == 2 && c.snap == 45 &&
              c.blink && c.turnSpeed == 0.8f && c.steady && c.rumble == 0.7f,
          "every word");
    const ConfigParse mixed = ParseConfig("preset strong\nvignette off");
    Check(mixed.config.vignette == 0 && mixed.config.snap == 45 && mixed.config.steady && mixed.errors.empty(), "a preset, and a word after it");
    const ConfigParse wrong = ParseConfig("vignette\nsnap 5\nnarrow 90\nturnspeed fast\nsparkle on\nsnap 30 40\nsteady");
    Check(wrong.errors == "line 1: vignette; line 2: snap 5; line 3: narrow 90; line 4: turnspeed fast; line 5: sparkle on; line 6: snap 30; line 7: steady" && !wrong.config.snap &&
              !wrong.config.steady,
          "what it does not know it names, and leaves as it was");
    Check(!ParseConfig("preset light\noff").config.on, "off");
    const Config view = ParseConfig("tint grey\nblinkhold 90\nblinkdark 0.5").config;
    Check(view.tint == 1 && view.blinkHold == 90 && view.blinkDark == 0.5f && none.config.tint == 0 && none.config.blinkHold == 60 && none.config.blinkDark == 1 && !Asks(view) &&
              ParseConfig("tint red\nblinkhold 5\nblinkdark 0").errors == "line 1: tint red; line 2: blinkhold 5; line 3: blinkdark 0",
          "the view's tuning words; alone they ask for nothing");
    const Config held = ParseConfig("test 0.6").config;
    Check(held.test == 0.6f && none.config.test < 0 && ParseConfig("test 2").config.test < 0, "test holds the level");
    Check(!Asks(none.config) && !Asks(Preset(0)) && Asks(Preset(1)) && Asks(Preset(2)) && Asks(held) && Asks(ParseConfig("preset off\nsnap 30").config) && !Asks(ParseConfig("shape floor\nclear 1").config),
          "nothing runs until something is asked for; a shape alone asks for nothing");
    Check(ConfigText(c) == "vignette medium, shape sides, narrow 12, around visor, clear 0.3, crosses moving, horizon always, snap 45, blink on, turnspeed 0.8, steady on, rumble 0.7" &&
              ConfigText(held).find("TEST: held at 0.6") != std::string::npos,
          "the words for the log");
    // The sword's lunge: by `steady`, or by its own word. A preset takes the word back, as it does every other.
    const Config soft = ParseConfig("lunge soft").config, hard = ParseConfig("preset light\nlunge hard").config, back = ParseConfig("lunge hard\npreset light").config;
    Check(!SoftLunge(Config{}) && !SoftLunge(none.config) && !SoftLunge(Preset(0)) && SoftLunge(Preset(1)) && SoftLunge(Preset(2)) && SoftLunge(c) && !SoftLunge(ParseConfig("steady on\noff").config),
          "the lunge is soft while steady is on, and only then");
    Check(SoftLunge(soft) && Asks(soft) && !soft.steady && hard.steady && !SoftLunge(hard) && SoftLunge(back) && SoftLunge(ParseConfig("steady on\nlunge hard\nlunge auto").config) &&
              !Asks(ParseConfig("lunge hard").config) && !Asks(ParseConfig("lunge auto").config),
          "... or by its own word, either way; `hard` alone asks for nothing");
    Check(ParseConfig("lunge fast\nlunge").errors == "line 1: lunge fast; line 2: lunge" && Words(Preset(1)).find("lunge") == std::string::npos && Words(hard).find("steady on\nlunge hard\n") != std::string::npos &&
              Words(ParseConfig(Words(hard)).config) == Words(hard) && Words(ParseConfig(Words(soft)).config) == Words(soft),
          "... and it is spelled out only when it is set, so the launcher's page keeps it and its cards stay as they were");
    std::printf(g_failures ? "FAILED (%d failures)\n" : "all passed (%d failures)\n", g_failures);
    return g_failures != 0;
}
