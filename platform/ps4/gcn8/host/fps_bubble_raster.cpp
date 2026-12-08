#include "fps_bubble_raster.h"

namespace pne::gcn8 {
namespace {
// 3x5 digit font, rows top->bottom, bits left->right.
constexpr std::uint8_t kDigits[10][5] = {
    {0b111,0b101,0b101,0b101,0b111},{0b010,0b110,0b010,0b010,0b111},
    {0b111,0b001,0b111,0b100,0b111},{0b111,0b001,0b111,0b001,0b111},
    {0b101,0b101,0b111,0b001,0b001},{0b111,0b100,0b111,0b001,0b111},
    {0b111,0b100,0b111,0b101,0b111},{0b111,0b001,0b010,0b010,0b010},
    {0b111,0b101,0b111,0b101,0b111},{0b111,0b101,0b111,0b001,0b111}};
void put(Rgba8Staging* s, std::uint32_t x, std::uint32_t y,
         std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    std::uint8_t* p = s->pixels + y * s->stride_bytes + x * 4;
    p[0]=r; p[1]=g; p[2]=b; p[3]=255;
}
}  // namespace

std::uint32_t fps_bubble_rasterize(const FpsOverlay& o,
                                   Rgba8Staging* s) noexcept {
    if (!o.visible || !s || !s->pixels || s->width == 0 ||
        s->height == 0 || s->stride_bytes < s->width * 4)
        return 0;
    const std::uint32_t margin = s->height * o.margin_permille / 1000;
    std::uint32_t d = s->height * o.diameter_permille / 1000;
    if (d < 8) d = 8;
    if (margin + d > s->width || margin + d > s->height) return 0;
    const std::int64_t cx = margin + d / 2, cy = margin + d / 2;
    const std::int64_t rad = d / 2;
    std::uint32_t written = 0;
    for (std::uint32_t y = margin; y < margin + d; ++y)
        for (std::uint32_t x = margin; x < margin + d; ++x) {
            const std::int64_t dx = (std::int64_t)x - cx;
            const std::int64_t dy = (std::int64_t)y - cy;
            if (dx*dx + dy*dy <= rad*rad) {
                put(s, x, y, 16, 16, 20); ++written;
            }
        }
    // FPS integer (<=3 digits) centered, white on the badge.
    std::uint32_t fps = o.fps_x10 / 10;
    if (fps > 999) fps = 999;
    char buf[4]; int n = 0;
    if (fps == 0) buf[n++] = '0';
    else { char tmp[3]; int t = 0;
        while (fps) { tmp[t++] = char('0' + fps % 10); fps /= 10; }
        while (t) buf[n++] = tmp[--t]; }
    const std::uint32_t scale = d / 24 ? d / 24 : 1;
    const std::uint32_t tw = (std::uint32_t)n * 4 * scale - scale;
    const std::uint32_t th = 5 * scale;
    if (tw > d || th > d) return written;
    const std::uint32_t x0 = margin + (d - tw) / 2;
    const std::uint32_t y0 = margin + (d - th) / 2;
    for (int i = 0; i < n; ++i)
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 3; ++col)
                if (kDigits[buf[i]-'0'][row] & (1 << (2-col)))
                    for (std::uint32_t sy = 0; sy < scale; ++sy)
                        for (std::uint32_t sx = 0; sx < scale; ++sx)
                            put(s, x0 + (std::uint32_t)i*4*scale +
                                    (std::uint32_t)col*scale + sx,
                                y0 + (std::uint32_t)row*scale + sy,
                                255, 255, 255);
    return written;
}
}  // namespace pne::gcn8
