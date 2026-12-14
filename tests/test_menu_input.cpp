#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include "../installer/menu_input.h"
#include "../installer/install_decision.h"
#include "../installer/fnv1a64.h"
#include "../installer/plugins_ini.h"

namespace {
const char* kPrx = "/data/GoldHEN/plugins/ps4_neural_engine.prx";

std::string ensure(const std::string& input, bool* changed) {
    char out[8192];
    int flag = 0;
    const std::size_t used = pne_plugins_ini_ensure(
        input.data(), input.size(), kPrx, out, sizeof(out), &flag);
    assert(used > 0);
    if (changed) *changed = flag != 0;
    std::string result(out, used);
    // Whatever went in, both registrations must hold after,
    // and ensuring again must be a byte-stable no-op.
    const PnePluginsIniState state = pne_plugins_ini_inspect(
        result.data(), result.size(), kPrx);
    assert(state.registered && state.notification);
    char out2[8192];
    int flag2 = 0;
    const std::size_t used2 = pne_plugins_ini_ensure(
        result.data(), result.size(), kPrx, out2, sizeof(out2),
        &flag2);
    assert(used2 == used && !flag2 &&
           std::memcmp(out, out2, used) == 0);
    return result;
}

void test_plugins_ini() {
    bool changed = false;
    // Empty / absent file: both sections created.
    std::string out = ensure("", &changed);
    assert(changed && out.find("[settings]") != std::string::npos &&
           out.find("show_load_notification=true") !=
               std::string::npos &&
           out.find("[default]") != std::string::npos &&
           out.find(kPrx) != std::string::npos);
    // Already complete: untouched.
    const std::string complete =
        "[settings]\nshow_load_notification=true\n[default]\n" +
        std::string(kPrx) + "\n";
    assert(ensure(complete, &changed) == complete && !changed);
    // Registered but notification missing (the load-proof gap):
    // key added, entry not duplicated.
    out = ensure("[default]\n" + std::string(kPrx) + "\n", &changed);
    assert(changed && out.find(kPrx) == out.rfind(kPrx));
    // Explicit off is normalized, other settings preserved.
    out = ensure("[settings]\nshow_load_notification=false\n"
                 "other_key=keep\n[default]\n" +
                     std::string(kPrx) + "\n",
                 &changed);
    assert(changed && out.find("other_key=keep") != std::string::npos &&
           out.find("false") == std::string::npos);
    // Commented-out registrations do not count.
    out = ensure("[settings]\n;show_load_notification=true\n"
                 "[default]\n;" +
                     std::string(kPrx) + "\n",
                 &changed);
    assert(changed);
    // Entry under the wrong section does not count; the other
    // section and its entries are preserved.
    out = ensure("[other]\n" + std::string(kPrx) +
                     "\n/other/plugin.prx\n",
                 &changed);
    assert(changed &&
           out.find("/other/plugin.prx") != std::string::npos);
    // Duplicate [default] sections: entry inserted once.
    out = ensure("[default]\n/a.prx\n[default]\n/b.prx\n", &changed);
    assert(out.find(kPrx) == out.rfind(kPrx));
    // Duplicate [settings] with a later off: normalized so the
    // last value the loader sees is on.
    out = ensure("[settings]\nshow_load_notification=true\n"
                 "[settings]\nshow_load_notification=false\n"
                 "[default]\n" +
                     std::string(kPrx) + "\n",
                 &changed);
    assert(changed && out.find("false") == std::string::npos);
    // CRLF, spaces and no trailing newline survive.
    out = ensure("[settings]\r\nshow_load_notification = true\r\n"
                 "[default]",
                 &changed);
    assert(changed && out.find(kPrx) != std::string::npos);
    // Long lines are not truncated into a false registration.
    std::string long_line = "[default]\n" + std::string(kPrx) +
                            std::string(600, 'x') + "\n";
    const PnePluginsIniState state = pne_plugins_ini_inspect(
        long_line.data(), long_line.size(), kPrx);
    assert(!state.registered);
    // No room: fail-closed zero, never a partial file.
    char tiny[16];
    int flag = 0;
    assert(pne_plugins_ini_ensure("", 0, kPrx, tiny, sizeof(tiny),
                                  &flag) == 0);
}
}  // namespace

int main() {
    const PneMenuButtons b{1u << 0, 1u << 1, 1u << 2,
                           1u << 3, 1u << 4, 1u << 5,
                           1u << 6, 1u << 7};
    PneMenuInput in{0};
    assert(pne_menu_input_sample(&in, &b, 0) == PNE_MENU_NONE);
    assert(pne_menu_input_sample(&in, &b, b.down) == PNE_MENU_DOWN);
    // Held: no repeat.
    assert(pne_menu_input_sample(&in, &b, b.down) == PNE_MENU_NONE);
    assert(pne_menu_input_sample(&in, &b, 0) == PNE_MENU_NONE);
    assert(pne_menu_input_sample(&in, &b, b.right) == PNE_MENU_RIGHT);
    assert(pne_menu_input_sample(&in, &b, b.right | b.confirm) ==
           PNE_MENU_CONFIRM);
    assert(pne_menu_input_sample(&in, &b, 0) == PNE_MENU_NONE);
    // Back wins over confirm in the same sample.
    assert(pne_menu_input_sample(&in, &b, b.back | b.confirm) ==
           PNE_MENU_BACK);
    assert(pne_menu_input_sample(nullptr, &b, b.up) == PNE_MENU_NONE);
    // L1/R1 tab switching (tray app Default/Per-game).
    assert(pne_menu_input_sample(&in, &b, 0) == PNE_MENU_NONE);
    assert(pne_menu_input_sample(&in, &b, b.tab_next) ==
           PNE_MENU_TAB_NEXT);
    assert(pne_menu_input_sample(&in, &b, b.tab_next) ==
           PNE_MENU_NONE);  // held: no repeat
    assert(pne_menu_input_sample(&in, &b, 0) == PNE_MENU_NONE);
    assert(pne_menu_input_sample(&in, &b, b.tab_prev | b.down) ==
           PNE_MENU_TAB_PREV);
    // Auto-repeat: press acts now, first repeat at 350 ms,
    // then every 80 ms; release stops it; confirm never
    // repeats.
    PneMenuInput rep{0};
    assert(pne_menu_input_sample_at(&rep, &b, b.down, 1000) ==
           PNE_MENU_DOWN);
    assert(pne_menu_input_sample_at(&rep, &b, b.down, 1349) ==
           PNE_MENU_NONE);
    assert(pne_menu_input_sample_at(&rep, &b, b.down, 1350) ==
           PNE_MENU_DOWN);
    assert(pne_menu_input_sample_at(&rep, &b, b.down, 1429) ==
           PNE_MENU_NONE);
    assert(pne_menu_input_sample_at(&rep, &b, b.down, 1430) ==
           PNE_MENU_DOWN);
    assert(pne_menu_input_sample_at(&rep, &b, 0, 1500) ==
           PNE_MENU_NONE);
    assert(pne_menu_input_sample_at(&rep, &b, b.confirm, 1600) ==
           PNE_MENU_CONFIRM);
    assert(pne_menu_input_sample_at(&rep, &b, b.confirm, 3000) ==
           PNE_MENU_NONE);
    // Seed on (re)connect: a button already held in the
    // first connected sample (the Cross that launched the
    // app) must not fire; release + press fires normally,
    // and a seeded direction does not auto-repeat.
    PneMenuInput seeded{};
    pne_menu_input_seed(&seeded, b.confirm | b.down);
    assert(pne_menu_input_sample_at(&seeded, &b,
                                    b.confirm | b.down, 100) ==
           PNE_MENU_NONE);
    assert(pne_menu_input_sample_at(&seeded, &b, b.down, 5000) ==
           PNE_MENU_NONE);
    assert(pne_menu_input_sample_at(&seeded, &b, 0, 5100) ==
           PNE_MENU_NONE);
    assert(pne_menu_input_sample_at(&seeded, &b, b.confirm,
                                    5200) == PNE_MENU_CONFIRM);
    pne_menu_input_seed(nullptr, b.down);  // no crash
    // Repeat never bursts: a long gap (save/flip stall while
    // held) yields one repeat, then the normal 80 ms cadence.
    PneMenuInput gap{};
    assert(pne_menu_input_sample_at(&gap, &b, b.left, 0) ==
           PNE_MENU_LEFT);
    assert(pne_menu_input_sample_at(&gap, &b, b.left, 10000) ==
           PNE_MENU_LEFT);
    assert(pne_menu_input_sample_at(&gap, &b, b.left, 10040) ==
           PNE_MENU_NONE);
    assert(pne_menu_input_sample_at(&gap, &b, b.left, 10080) ==
           PNE_MENU_LEFT);
    // Switching held direction replaces the repeat target;
    // the released direction never repeats afterwards.
    PneMenuInput sw{};
    assert(pne_menu_input_sample_at(&sw, &b, b.down, 0) ==
           PNE_MENU_DOWN);
    assert(pne_menu_input_sample_at(&sw, &b, b.down | b.up,
                                    100) == PNE_MENU_UP);
    assert(pne_menu_input_sample_at(&sw, &b, b.up, 449) ==
           PNE_MENU_NONE);
    assert(pne_menu_input_sample_at(&sw, &b, b.up, 450) ==
           PNE_MENU_UP);
    // Back/tabs never repeat, however long held.
    PneMenuInput once{};
    assert(pne_menu_input_sample_at(&once, &b, b.back, 0) ==
           PNE_MENU_BACK);
    assert(pne_menu_input_sample_at(&once, &b, b.back, 5000) ==
           PNE_MENU_NONE);
    assert(pne_menu_input_sample_at(&once, &b, 0, 5100) ==
           PNE_MENU_NONE);
    assert(pne_menu_input_sample_at(&once, &b, b.tab_next,
                                    5200) == PNE_MENU_TAB_NEXT);
    assert(pne_menu_input_sample_at(&once, &b, b.tab_next,
                                    9000) == PNE_MENU_NONE);
    // Menu-first launch: install once, then menu only; a
    // missing marker/copy reinstalls, an incomplete
    // plugins.ini is repaired without recopying the PRX.
    assert(pne_install_decision(1, 1, 1) ==
           PNE_MENU_ONLY_ALREADY_INSTALLED);
    assert(pne_install_decision(1, 1, 0) == PNE_CONFIGURE_ONLY);
    assert(pne_install_decision(0, 1, 1) == PNE_INSTALL_THEN_MENU);
    assert(pne_install_decision(0, 1, 0) == PNE_INSTALL_THEN_MENU);
    assert(pne_install_decision(1, 0, 1) == PNE_INSTALL_THEN_MENU);
    assert(pne_install_decision(0, 0, 0) == PNE_INSTALL_THEN_MENU);
    // Published FNV-1a 64 vectors pin the shared fingerprint
    // (installer marker = menu save log = plugin config log).
    assert(pne_fnv1a64("", 0) == 0xcbf29ce484222325ULL);
    assert(pne_fnv1a64("a", 1) == 0xaf63dc4c8601ec8cULL);
    assert(pne_fnv1a64("foobar", 6) == 0x85944171f73967e8ULL);
    std::uint64_t streamed = PNE_FNV1A64_OFFSET;
    streamed = pne_fnv1a64_update(streamed, "foo", 3);
    streamed = pne_fnv1a64_update(streamed, "bar", 3);
    assert(streamed == pne_fnv1a64("foobar", 6));
    test_plugins_ini();
    std::printf("menu_input ok\n");
    return 0;
}
