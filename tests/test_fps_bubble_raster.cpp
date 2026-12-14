#include <cassert>
#include <algorithm>
#include <vector>
#include "fps_bubble_raster.h"
using namespace pne::gcn8;

// Host proof tests call state-changing functions inside
// assert() (probe report, self-test prepare, dispatch
// simulation); under NDEBUG those calls compile out and
// the test passes vacuously -- found 2026-12-11, when a
// Release run printed `mismatches=4096` for the self-test
// yet still printed "ok". Refuse that build instead of
// pretending to prove anything. CI builds with no build
// type, so asserts stay live there.
#ifdef NDEBUG
#error "Build host proof tests with asserts enabled (no NDEBUG)"
#endif
int main() {
    std::vector<std::uint8_t> px(640 * 360 * 4, 0);
    Rgba8Staging s{px.data(), 640, 360, 640 * 4};
    FpsOverlay o; o.visible = false; o.fps_x10 = 600;
    assert(fps_bubble_rasterize(o, &s) == 0);
    o.visible = true;
    const std::uint32_t n = fps_bubble_rasterize(o, &s);
    assert(n > 100);
    // Top-left badge: default deep lens is translucent glass
    // (alpha below opaque inside), far corner untouched.
    const std::uint32_t margin = 360 * 16 / 1000, d = 360 * 72 / 1000;
    const std::uint8_t* c = &px[((margin + d/2) * 640 + margin + d/2) * 4];
    assert(c[3] > 0 && c[3] < 255);
    assert(px[(359 * 640 + 639) * 4 + 3] == 0);
    Rgba8Staging bad{nullptr, 640, 360, 640 * 4};
    assert(fps_bubble_rasterize(o, &bad) == 0);
    // Menu panel: closed draws nothing; open draws the
    // left-anchored Minimal White card (Deniz spec
    // 2026-12-13), every pixel opaque, selected row graphite
    // with the teal accent strip, label/value on one row.
    RenderMenuState menu;
    assert(render_menu_rasterize(menu, &s) == 0);
    menu.open = true;
    menu.row = RenderMenuRow::effects;
    menu.pending.multiplier = 4;
    std::fill(px.begin(), px.end(), 0);
    RenderMenuPanel panel{};
    assert(render_menu_panel_geometry(640, 360, &panel));
    assert(panel.x == 640 / 48);  // left side, not centered
    const std::uint32_t m = render_menu_rasterize(menu, &s);
    assert(m > panel.w * panel.h * 9 / 10);
    assert(m <= panel.w * panel.h);
    // Minimal White glass: panel alpha 175 inside the
    // card (more translucent), untouched outside it.
    for (std::uint32_t y = panel.y + 20;
         y < panel.y + panel.h - 20; ++y)
        for (std::uint32_t x = panel.x + 20;
             x < panel.x + panel.w - 20; ++x)
            assert(px[(y * 640 + x) * 4 + 3] >= 175);
    assert(px[(panel.y * 640 + 639) * 4 + 3] == 0);
    const std::uint32_t rows_top = panel.y + panel.header_h;
    const std::uint8_t* sel =
        &px[((rows_top + panel.row_h / 2) * 640 + panel.x +
             panel.w / 2) * 4];
    assert(sel[3] >= 175);
    const std::uint8_t* strip =
        &px[((rows_top + panel.row_h / 2) * 640 + panel.x + 4) *
            4];
    assert(strip[0] == 17 && strip[1] == 24 &&
           strip[2] == 39);  // Minimal White dark accent
    // Header + row labels drawn (dark glyph pixels).
    bool label_white = false;
    for (std::uint32_t y = panel.y; y < rows_top + panel.row_h;
         ++y)
        for (std::uint32_t x = panel.x; x < panel.x + panel.w;
             ++x) {
            const std::uint8_t* q = &px[(y * 640 + x) * 4];
            if (q[0] < 60 && q[1] < 60 && q[2] < 80 && q[3] == 255)
                label_white = true;
        }
    assert(label_white);
    // Panel-sized staging (in-game path) writes the same
    // pixel count as the full-frame raster.
    {
        std::vector<std::uint8_t> pst(panel.w * panel.h * 4, 0);
        Rgba8Staging ps{pst.data(), panel.w, panel.h,
                        panel.w * 4};
        assert(render_menu_rasterize_panel(menu, &ps, 640,
                                           360) == m);
    }
    // 4K geometry: left-anchored, capped at 960x1440 (the
    // presented 1080p proportions would be 1520x2030 =
    // 3.08M px, unaffordable as a per-flip CPU blit; device
    // 0.21 measured 6.8ms for the old 941k panel), row
    // height giving font scale 3 instead of the old 2.
    RenderMenuPanel panel4k{};
    assert(render_menu_panel_geometry(3840, 2160, &panel4k));
    assert(panel4k.w == 960 && panel4k.h == 1440);
    assert(panel4k.x == 3840 / 48);
    assert(panel4k.row_h == 49);  // (1440-168-80)/24, text 40px
    RenderMenuPanel panel1080{};
    assert(render_menu_panel_geometry(1920, 1080, &panel1080));
    assert(panel1080.w == 652 && panel1080.h == 950);
    assert(panel1080.row_h == 34);  // smaller panel, text 28px
    // Bitmap font: width, clipping, unknown glyph = space.
    assert(overlay_text_width("FPS", 2) == 3 * 4 * 2 - 2);
    assert(overlay_text_width("", 2) == 0);
    std::fill(px.begin(), px.end(), 0);
    assert(overlay_text_rasterize(&s, 0, 0, 2, "NR 4X", 255,
                                  255, 255) > 0);
    assert(overlay_text_rasterize(&s, 639, 359, 2, "FPS", 255,
                                  255, 255) >= 0);
    assert(overlay_text_rasterize(&bad, 0, 0, 2, "FPS", 255,
                                  255, 255) == 0);
    assert(overlay_text_rasterize(&s, 0, 0, 0, "FPS", 255, 255,
                                  255) == 0);
    // Temperature line inside the bubble (1080p staging so the
    // badge is large): known draws light-blue glyphs, unknown
    // draws "--" in the same slot, alert draws red.
    {
        std::vector<std::uint8_t> big(1920 * 1080 * 4, 0);
        Rgba8Staging bs{big.data(), 1920, 1080, 1920 * 4};
        FpsOverlay to;
        to.visible = true;
        to.fps_x10 = 600;
        to.temperature_display = true;
        to.temperature_known = true;
        to.temperature_c_x10 = 720;
        assert(fps_bubble_rasterize(to, &bs) > 100);
        auto has_color = [&](std::uint8_t r, std::uint8_t g,
                             std::uint8_t b) {
            for (std::size_t i = 0; i + 3 < big.size(); i += 4)
                if (big[i] == r && big[i + 1] == g && big[i + 2] == b)
                    return true;
            return false;
        };
        assert(has_color(180, 220, 255));   // temperature glyphs
        assert(!has_color(255, 80, 80));    // no alert
        std::fill(big.begin(), big.end(), 0);
        to.temperature_known = false;       // "--"
        assert(fps_bubble_rasterize(to, &bs) > 100);
        assert(has_color(180, 220, 255));
        std::fill(big.begin(), big.end(), 0);
        to.temperature_known = true;
        to.temperature_c_x10 = 900;
        to.temperature_alert = true;
        assert(fps_bubble_rasterize(to, &bs) > 100);
        assert(has_color(255, 80, 80));     // alert red
        std::fill(big.begin(), big.end(), 0);
        to.temperature_display = false;
        to.temperature_alert = false;
        assert(fps_bubble_rasterize(to, &bs) > 100);
        assert(!has_color(180, 220, 255));  // no temp line
    }
    // All 10 bubble styles draw visibly different staging,
    // and bubble size changes the drawn diameter for real.
    {
        std::vector<std::uint8_t> big(1920 * 1080 * 4, 0);
        Rgba8Staging bs{big.data(), 1920, 1080, 1920 * 4};
        FpsOverlay so;
        so.visible = true;
        so.fps_x10 = 600;
        so.temperature_display = true;
        so.temperature_known = true;
        so.temperature_c_x10 = 620;
        std::vector<std::vector<std::uint8_t>> renders;
        for (int i = 0; i < 10; ++i) {
            std::fill(big.begin(), big.end(), 0);
            so.bubble_style = static_cast<BubbleStyle>(i);
            so.diameter_permille =
                bubble_diameter_permille(kBubbleSizeDefaultIndex);
            assert(fps_bubble_rasterize(so, &bs) > 100);
            renders.push_back(big);
        }
        for (int i = 0; i < 10; ++i)
            for (int j = i + 1; j < 10; ++j)
                assert(renders[i] != renders[j]);
        // Invalid style falls back to the deep lens render.
        std::fill(big.begin(), big.end(), 0);
        so.bubble_style = static_cast<BubbleStyle>(99);
        assert(fps_bubble_rasterize(so, &bs) > 100);
        assert(big == renders[0]);
        // Size: smallest < default < largest drawn area, and
        // the largest reaches farther right than the smallest.
        auto extent = [&](std::uint8_t size_index) {
            std::fill(big.begin(), big.end(), 0);
            so.bubble_style = BubbleStyle::deep_lens;
            so.diameter_permille =
                bubble_diameter_permille(size_index);
            const std::uint32_t written =
                fps_bubble_rasterize(so, &bs);
            std::uint32_t max_x = 0;
            for (std::uint32_t y = 0; y < 1080; ++y)
                for (std::uint32_t x = 0; x < 1920; ++x)
                    if (big[(y * 1920 + x) * 4 + 3] != 0 &&
                        x > max_x)
                        max_x = x;
            return std::pair<std::uint32_t, std::uint32_t>(
                written, max_x);
        };
        const auto small = extent(0);
        const auto normal = extent(kBubbleSizeDefaultIndex);
        const auto large = extent(9);
        assert(small.first < normal.first &&
               normal.first < large.first);
        assert(small.second < normal.second &&
               normal.second < large.second);
    }
    // Simple style (Deniz, 2026-12-12): solid opaque badge.
    // The device forces it at the default size (2026-12-13:
    // at the smallest size, d=77 at 2160p, the numbers were
    // illegible on screen). Default is d=155 at 2160p
    // (72 permille), ~18.6k pixels; every drawn pixel is
    // fully opaque, and the FPS digits are legible-sized:
    // font scale d/18 = 8, so glyphs are 24x40 px.
    {
        std::vector<std::uint8_t> big(3840 * 2160 * 4, 0);
        Rgba8Staging bs{big.data(), 3840, 2160, 3840 * 4};
        FpsOverlay so;
        so.visible = true;
        so.fps_x10 = 600;
        so.temperature_display = true;
        so.temperature_known = false;  // draws "--"
        so.bubble_style = BubbleStyle::simple;
        so.diameter_permille =
            bubble_diameter_permille(kBubbleSizeDefaultIndex);
        const std::uint32_t written =
            fps_bubble_rasterize(so, &bs);
        assert(written > 15000 && written < 22000);
        for (std::size_t i = 3; i < big.size(); i += 4)
            assert(big[i] == 0 || big[i] == 255);
        const std::uint32_t margin = 2160 * 16 / 1000;
        const std::uint32_t d = 2160 * 72 / 1000;
        const std::uint8_t* c =
            &big[((margin + d / 2) * 3840 + margin + d / 2) * 4];
        assert(c[3] == 255);
        // Legibility proof: bounding box of the white FPS
        // digit pixels inside the rim (rim excluded by
        // radius) must be at least 35 px tall and 50 px
        // wide -- the old smallest-size render measured
        // 15x21. The temperature "--" is light blue, so it
        // does not pollute the white box.
        const std::int64_t cx = margin + d / 2;
        const std::int64_t cy = margin + d / 2;
        const std::int64_t inner = d / 2 - 8;
        std::uint32_t min_x = 3840, max_x = 0;
        std::uint32_t min_y = 2160, max_y = 0;
        for (std::uint32_t y = margin; y < margin + d; ++y)
            for (std::uint32_t x = margin; x < margin + d;
                 ++x) {
                const std::uint8_t* q =
                    &big[(y * 3840 + x) * 4];
                if (q[0] != 255 || q[1] != 255 ||
                    q[2] != 255)
                    continue;
                const std::int64_t dx = (std::int64_t)x - cx;
                const std::int64_t dy = (std::int64_t)y - cy;
                if (dx * dx + dy * dy > inner * inner)
                    continue;
                if (x < min_x) min_x = x;
                if (x > max_x) max_x = x;
                if (y < min_y) min_y = y;
                if (y > max_y) max_y = y;
            }
        assert(max_y >= min_y && max_y - min_y + 1 >= 35);
        assert(max_x >= min_x && max_x - min_x + 1 >= 50);
    }
    // Displayed-values key (raster-cache fix): overlays that
    // differ only in the tenths the raster never draws share
    // a key AND rasterize byte-identically; overlays that
    // differ in a shown digit differ in both.
    {
        FpsOverlay base{};
        base.visible = true;
        base.fps_x10 = 600;              // shown 60
        base.temperature_display = true;
        base.temperature_known = true;
        base.temperature_c_x10 = 720;    // shown 72C
        const BubbleDisplayedValues shown =
            fps_bubble_displayed_values(base);
        assert(shown.fps == 60 && shown.temperature_c == 72);
        FpsOverlay tenths = base;
        tenths.fps_x10 = 609;            // still shown 60
        tenths.temperature_c_x10 = 729;  // still shown 72C
        assert(fps_bubble_displayed_values(tenths) == shown);
        FpsOverlay next_fps = base;
        next_fps.fps_x10 = 610;          // shown 61
        assert(!(fps_bubble_displayed_values(next_fps) == shown));
        assert(fps_bubble_displayed_values(next_fps).fps == 61);
        FpsOverlay next_temp = base;
        next_temp.temperature_c_x10 = 730;  // shown 73C
        assert(!(fps_bubble_displayed_values(next_temp) == shown));
        // Negative temperatures truncate toward zero, as the
        // raster does: -15 and -19 both show -1C, -20 shows -2C.
        FpsOverlay neg = base;
        neg.temperature_c_x10 = -15;
        assert(fps_bubble_displayed_values(neg).temperature_c == -1);
        neg.temperature_c_x10 = -19;
        assert(fps_bubble_displayed_values(neg).temperature_c == -1);
        neg.temperature_c_x10 = -20;
        assert(fps_bubble_displayed_values(neg).temperature_c == -2);
        // Unknown temperature ignores the raw tenths: "--".
        FpsOverlay unknown = base;
        unknown.temperature_known = false;
        unknown.temperature_c_x10 = 9999;
        FpsOverlay unknown2 = unknown;
        unknown2.temperature_c_x10 = -999;
        assert(fps_bubble_displayed_values(unknown) ==
               fps_bubble_displayed_values(unknown2));
        // Alert flag is a shown value too.
        FpsOverlay alert = base;
        alert.temperature_alert = true;
        assert(!(fps_bubble_displayed_values(alert) == shown));
        // Out-of-range styles all fall back to deep_lens.
        FpsOverlay bad_style = base;
        bad_style.bubble_style = static_cast<BubbleStyle>(99);
        FpsOverlay bad_style2 = base;
        bad_style2.bubble_style = static_cast<BubbleStyle>(250);
        assert(fps_bubble_displayed_values(bad_style) ==
               fps_bubble_displayed_values(bad_style2));
        assert(fps_bubble_displayed_values(bad_style) == shown);
        // Byte-identity sweep: tenths-only changes rasterize
        // identically (1080p staging, so the temperature line
        // is actually drawn); a shown-digit change changes
        // the render.
        std::vector<std::uint8_t> a(1920 * 1080 * 4, 0),
            b(1920 * 1080 * 4, 0);
        Rgba8Staging sa{a.data(), 1920, 1080, 1920 * 4};
        Rgba8Staging sb{b.data(), 1920, 1080, 1920 * 4};
        for (std::uint32_t fx = 0; fx <= 9000; fx += 1000) {
            for (std::int32_t tc = -990; tc <= 9010; tc += 2000) {
                FpsOverlay o1 = base, o2 = base;
                o1.fps_x10 = fx;
                o1.temperature_c_x10 = tc;
                o2.fps_x10 = fx + 9;
                o2.temperature_c_x10 = tc + 9;
                if (fps_bubble_displayed_values(o1) ==
                    fps_bubble_displayed_values(o2)) {
                    std::fill(a.begin(), a.end(), 0);
                    std::fill(b.begin(), b.end(), 0);
                    // Hoisted out of assert(): rasterize writes
                    // the buffers, so it must run even when
                    // asserts compile out (see NDEBUG guard).
                    const std::uint32_t w1 =
                        fps_bubble_rasterize(o1, &sa);
                    const std::uint32_t w2 =
                        fps_bubble_rasterize(o2, &sb);
                    assert(w1 == w2);
                    assert(a == b);
                }
            }
        }
        {
            FpsOverlay o1 = base, o2 = base;
            o2.fps_x10 = 610;
            std::fill(a.begin(), a.end(), 0);
            std::fill(b.begin(), b.end(), 0);
            const std::uint32_t w1 = fps_bubble_rasterize(o1, &sa);
            const std::uint32_t w2 = fps_bubble_rasterize(o2, &sb);
            assert(w1 > 0);
            assert(w2 > 0);
            assert(a != b);
        }
    }
    // Menu values are drawn as text on the right side of
    // each row: changing only the multiplier changes pixels
    // in the value area, and the font scale grows with the
    // panel (2160p glyphs are not the 360p glyphs).
    {
        std::vector<std::uint8_t> a(1920 * 1080 * 4, 0);
        std::vector<std::uint8_t> b(1920 * 1080 * 4, 0);
        Rgba8Staging sa{a.data(), 1920, 1080, 1920 * 4};
        Rgba8Staging sb{b.data(), 1920, 1080, 1920 * 4};
        RenderMenuState menu;
        menu.open = true;
        menu.row = RenderMenuRow::multiplier;
        menu.pending = universal_default_render_config(1);
        assert(render_menu_rasterize(menu, &sa) > 0);
        menu.pending.multiplier = 10;
        assert(render_menu_rasterize(menu, &sb) > 0);
        // Value area of the multiplier row (row 1, after
        // EFFECTS): right half of the left panel, same
        // baseline as its label.
        RenderMenuPanel mp{};
        assert(render_menu_panel_geometry(1920, 1080, &mp));
        const std::uint32_t panel_w = mp.w;
        const std::uint32_t x0 = mp.x;
        const std::uint32_t y0 =
            mp.y + mp.header_h + mp.row_h;
        const std::uint32_t row_h = mp.row_h;
        bool value_differs = false;
        bool value_white = false;
        for (std::uint32_t y = y0; y < y0 + row_h; ++y)
            for (std::uint32_t x = x0 + panel_w / 2;
                 x < x0 + panel_w; ++x) {
                const std::size_t at = (y * 1920 + x) * 4;
                if (a[at] != b[at] || a[at + 1] != b[at + 1] ||
                    a[at + 2] != b[at + 2])
                    value_differs = true;
                // Selected value is drawn in the theme
                // accent (Minimal White dark, near-black).
                if (a[at] < 60 && a[at + 1] < 60 &&
                    a[at + 3] == 255)
                    value_white = true;
            }
        assert(value_white && value_differs);
    }
    // Themes: every theme renders the panel, palettes
    // differ, and the Themes submenu draws header + 10 rows
    // with the cursor preview changing pixels.
    {
        std::vector<std::uint8_t> a(1920 * 1080 * 4, 0);
        std::vector<std::uint8_t> b(1920 * 1080 * 4, 0);
        Rgba8Staging sa{a.data(), 1920, 1080, 1920 * 4};
        Rgba8Staging sb{b.data(), 1920, 1080, 1920 * 4};
        RenderMenuState menu;
        menu.open = true;
        menu.pending = universal_default_render_config(1);
        menu.saved = menu.pending;
        assert(menu.pending.menu_theme ==
               MenuTheme::minimal_white);
        RenderMenuPanel tp{};
        assert(render_menu_panel_geometry(1920, 1080, &tp));
        std::fill(a.begin(), a.end(), 0);
        const std::uint32_t panel_px =
            render_menu_rasterize(menu, &sa);
        assert(panel_px > tp.w * tp.h * 9 / 10);
        for (int t = 0;
             t < static_cast<int>(MenuTheme::count); ++t) {
            std::fill(a.begin(), a.end(), 0);
            menu.pending.menu_theme = static_cast<MenuTheme>(t);
            assert(render_menu_rasterize(menu, &sa) == panel_px);
        }
        // Carbon Pro vs Minimal White panel pixels differ
        // (dark/light), as do the three light themes.
        menu.pending.menu_theme = MenuTheme::carbon_pro;
        std::fill(a.begin(), a.end(), 0);
        assert(render_menu_rasterize(menu, &sa) == panel_px);
        menu.pending.menu_theme = MenuTheme::minimal_white;
        std::fill(b.begin(), b.end(), 0);
        assert(render_menu_rasterize(menu, &sb) == panel_px);
        assert(a != b);
        // Invalid theme: palette falls back to Carbon Pro
        // (selected-row pixel identical) but the THEMES row
        // value reads INVALID, so the panels differ.
        menu.pending.menu_theme = static_cast<MenuTheme>(99);
        std::fill(b.begin(), b.end(), 0);
        assert(render_menu_rasterize(menu, &sb) == panel_px);
        const std::size_t sel_at =
            ((tp.y + tp.header_h + tp.row_h / 2) * 1920 +
             tp.x + tp.w / 2) * 4;
        assert(a[sel_at] == b[sel_at] &&
               a[sel_at + 1] == b[sel_at + 1] &&
               a[sel_at + 2] == b[sel_at + 2]);
        assert(a != b);
        // Themes submenu: header + 10 theme rows.
        menu.pending.menu_theme = MenuTheme::carbon_pro;
        menu.saved.menu_theme = MenuTheme::carbon_pro;
        menu.themes_open = true;
        menu.theme_cursor = 3;  // Carbon Pro, the default
        std::fill(a.begin(), a.end(), 0);
        assert(render_menu_rasterize(menu, &sa) == panel_px);
        menu.theme_cursor = 5;
        menu.pending.menu_theme = MenuTheme::minimal_white;
        std::fill(b.begin(), b.end(), 0);
        assert(render_menu_rasterize(menu, &sb) == panel_px);
        assert(a != b);
        // Tray-app tabs: Default vs Per-game list vs title-id
        // editor all draw the full Carbon Pro card and differ
        // from each other (tab bar + body), same panel size
        // as the in-game menu.
        menu.themes_open = false;
        menu.pending.menu_theme = MenuTheme::carbon_pro;
        menu.saved.menu_theme = MenuTheme::carbon_pro;
        menu.tabs_enabled = true;
        menu.tab = RenderMenuTab::default_profile;
        std::fill(a.begin(), a.end(), 0);
        assert(render_menu_rasterize(menu, &sa) == panel_px);
        menu.tab = RenderMenuTab::per_game;
        menu.per_game_list_open = true;
        menu.per_game_count = 1;
        std::uint64_t game_key = 0;
        assert(title_key_from_title_id("CUSA12345", &game_key));
        menu.per_game_keys[0] = game_key;
        menu.per_game_cursor = 0;
        std::fill(b.begin(), b.end(), 0);
        assert(render_menu_rasterize(menu, &sb) == panel_px);
        assert(a != b);
        // Carbon Pro teal accent present in the tab view.
        bool teal = false;
        for (std::size_t i = 0; i + 3 < b.size(); i += 4)
            if (b[i] == 45 && b[i + 1] == 212 && b[i + 2] == 191)
                teal = true;
        assert(teal);
        menu.per_game_list_open = false;
        menu.title_editor_open = true;
        std::fill(b.begin(), b.end(), 0);
        assert(render_menu_rasterize(menu, &sb) == panel_px);
        assert(a != b);
    }

    // Audit regressions (in-game menu + bubble):
    // translucent layers composite source-over (selected
    // row over the alpha-175 Minimal White panel keeps the
    // panel under it: alpha 239, not the raw 205), the
    // style-03 track stays visible on the selected light
    // row, geometry/permille overflow fails closed, an
    // even-diameter bubble is symmetric in its box, and
    // menu text never paints outside the panel.
    {
        std::vector<std::uint8_t> big(1920 * 1080 * 4, 0);
        Rgba8Staging bs{big.data(), 1920, 1080, 1920 * 4};
        RenderMenuState menu;
        menu.open = true;
        menu.row = RenderMenuRow::multiplier;
        menu.pending = universal_default_render_config(1);
        menu.saved = menu.pending;
        assert(menu.pending.menu_theme ==
               MenuTheme::minimal_white);
        assert(render_menu_rasterize(menu, &bs) > 0);
        RenderMenuPanel mp{};
        assert(render_menu_panel_geometry(1920, 1080, &mp));
        assert(mp.w == 652 && mp.h == 950 && mp.x == 40);
        const std::uint32_t row_y =
            mp.y + mp.header_h + mp.row_h;
        const std::uint8_t* sel =
            &big[((row_y + mp.row_h / 2) * 1920 + mp.x +
                  mp.w / 2) * 4];
        assert(sel[3] == 239);  // 205 over 175, source-over
        const std::uint32_t bar_x = mp.x + mp.w * 52 / 100;
        const std::uint32_t bar_w = mp.w * 18 / 100;
        const std::uint8_t* track =
            &big[((row_y + mp.row_h / 2) * 1920 + bar_x +
                  bar_w - 5) * 4];
        // Neutral gray track (160,160,160): zero blue.
        assert(track[0] == 160 && track[1] == 160 &&
               track[2] == 160 && track[3] == 255);
        const std::uint8_t* fill =
            &big[((row_y + mp.row_h / 2) * 1920 + bar_x + 5) *
                 4];
        assert(fill[0] == 255 && fill[1] == 255 &&
               fill[2] == 255);
        // Nothing painted outside the panel rectangle.
        for (std::uint32_t y = 0; y < 1080; ++y)
            for (std::uint32_t x = 0; x < 1920; ++x) {
                if (x >= mp.x && x < mp.x + mp.w &&
                    y >= mp.y && y < mp.y + mp.h)
                    continue;
                assert(big[(y * 1920 + x) * 4 + 3] == 0);
            }
        // Overflow fails closed, never wraps into bounds.
        FpsOverlay ov;
        ov.visible = true;
        ov.margin_permille = 0xffffffffu;
        ov.diameter_permille = 0xffffffffu;
        assert(fps_bubble_rasterize(ov, &bs) == 0);
        Rgba8Staging bad_stride{big.data(), 0x40000001u, 10,
                                4};
        ov.margin_permille = 16;
        ov.diameter_permille = 72;
        assert(fps_bubble_rasterize(ov, &bad_stride) == 0);
        RenderMenuPanel huge{};
        assert(!render_menu_panel_geometry(0xffffffffu, 1080,
                                           &huge));
        assert(overlay_text_width("FPS", 0xffffffffu) ==
               0xffffffffu);
        // Even diameter: rim reaches all four box edges.
        std::vector<std::uint8_t> sq(1000 * 1000 * 4, 0);
        Rgba8Staging ss{sq.data(), 1000, 1000, 1000 * 4};
        FpsOverlay ev;
        ev.visible = true;
        ev.fps_x10 = 600;
        ev.margin_permille = 10;    // margin 10
        ev.diameter_permille = 100; // d = 100, even
        ev.bubble_style = BubbleStyle::simple;
        ev.temperature_display = false;
        assert(fps_bubble_rasterize(ev, &ss) > 7000);
        auto alpha_at = [&](std::uint32_t x, std::uint32_t y) {
            return sq[(y * 1000 + x) * 4 + 3];
        };
        assert(alpha_at(10, 60) == 255);   // left
        assert(alpha_at(109, 60) == 255);  // right
        assert(alpha_at(60, 10) == 255);   // top
        assert(alpha_at(60, 109) == 255);  // bottom
        assert(alpha_at(10, 10) == 0);     // corner
        assert(alpha_at(109, 109) == 0);
    }

    // Bar gate (Deniz 2026-12-14): slider bars are white
    // fill over gray track with ZERO blue in every theme.
    // Scan the drawn track centre line of a bar row in
    // all 10 themes: every bar pixel must be neutral
    // (r==g==b). The old slate tracks fail this.
    {
        assert(kMenuBarFill.r == kMenuBarFill.g &&
               kMenuBarFill.g == kMenuBarFill.b);
        assert(kMenuBarTrackLight.r == kMenuBarTrackLight.g &&
               kMenuBarTrackLight.g == kMenuBarTrackLight.b);
        assert(kMenuBarTrackDark.r == kMenuBarTrackDark.g &&
               kMenuBarTrackDark.g == kMenuBarTrackDark.b);
        RenderMenuPanel mp{};
        assert(render_menu_panel_geometry(1920, 1080, &mp));
        const std::uint32_t bar_x = mp.x + mp.w * 52 / 100;
        const std::uint32_t bar_w = mp.w * 18 / 100;
        const std::uint32_t row_y =
            mp.y + mp.header_h +
            static_cast<std::uint32_t>(
                RenderMenuRow::multiplier) * mp.row_h;
        for (std::uint32_t t = 0;
             t < static_cast<std::uint32_t>(MenuTheme::count);
             ++t) {
            std::vector<std::uint8_t> img(1920 * 1080 * 4, 0);
            Rgba8Staging st{img.data(), 1920, 1080, 1920 * 4};
            RenderMenuState menu;
            menu.open = true;
            menu.row = RenderMenuRow::multiplier;
            menu.pending = universal_default_render_config(1);
            menu.pending.menu_theme =
                static_cast<MenuTheme>(t);
            menu.saved = menu.pending;
            assert(render_app_menu_rasterize(menu, &st) > 0);
            const std::uint32_t cy = row_y + mp.row_h / 2;
            for (std::uint32_t x = bar_x + 6;
                 x < bar_x + bar_w - 6; ++x) {
                const std::uint8_t* px =
                    &img[(cy * 1920 + x) * 4];
                assert(px[0] == px[1] && px[1] == px[2]);
                assert(px[3] == 255);
            }
        }
    }

    // Dirty redraw (app navigation): patching the changed
    // row bands is byte-identical to a full redraw and
    // writes a small fraction of the panel pixels; a
    // structural change (theme) falls back to full.
    {
        RenderConfigStore store{};
        RenderMenuState menu{};
        assert(render_menu_open_tabs(&menu, &store));
        std::vector<std::uint8_t> img(1920 * 1080 * 4, 0);
        Rgba8Staging st{img.data(), 1920, 1080, 1920 * 4};
        const std::uint32_t full =
            render_app_menu_rasterize(menu, &st);
        assert(full > 0);
        auto check_dirty = [&](const RenderMenuState& next,
                               std::uint32_t max_written) {
            std::vector<std::uint8_t> ref = img;
            Rgba8Staging rs{ref.data(), 1920, 1080, 1920 * 4};
            assert(render_app_menu_rasterize(next, &rs) > 0);
            const std::uint32_t written =
                render_app_menu_rasterize_dirty(menu, next, &st);
            assert(written > 0 && written <= max_written);
            assert(img == ref);
            menu = next;
        };
        RenderMenuState next = menu;
        next.row = RenderMenuRow::sharpness;  // move: 2 rows
        check_dirty(next, full / 8);
        next = menu;
        next.pending.sharpness = 80;  // adjust: 1 row
        check_dirty(next, full / 16);
        next = menu;
        next.row = RenderMenuRow::effects;  // wrap-ish move
        next.pending.effects_enabled = false;
        check_dirty(next, full / 8);
        next = menu;  // no change: nothing repainted
        check_dirty(next, 1);
        next = menu;  // theme change: full fallback
        next.pending.menu_theme = MenuTheme::carbon_pro;
        check_dirty(next, full);
        next = menu;  // submenu open: full fallback
        next.themes_open = true;
        check_dirty(next, full);
    }
    return 0;
}
