#include "adaptive_sr_cmdbuf.h"

namespace pne::gcn8 {
namespace {

bool valid_rect(float x0, float y0, float x1, float y1) noexcept {
    // The bounds comparisons also reject NaN and infinities, so no
    // <cmath> is needed (OpenOrbis libc++ chain, as in the scheduler).
    return x0 >= 0.0f && y0 >= 0.0f && x1 <= 1.0f && y1 <= 1.0f &&
           x0 < x1 && y0 < y1;
}

struct Rect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 1.0f;
    float y1 = 1.0f;
};

bool intersect(Rect a, Rect b, Rect* out) noexcept {
    out->x0 = a.x0 > b.x0 ? a.x0 : b.x0;
    out->y0 = a.y0 > b.y0 ? a.y0 : b.y0;
    out->x1 = a.x1 < b.x1 ? a.x1 : b.x1;
    out->y1 = a.y1 < b.y1 ? a.y1 : b.y1;
    return out->x0 < out->x1 && out->y0 < out->y1;
}

}  // namespace

SrCmdError parse_cmd_buffer(const std::uint32_t* dwords,
                            std::size_t dword_count,
                            SrCmdDecodeFn decode, void* decode_user,
                            SrDrawSample* out, std::size_t out_capacity,
                            std::size_t* out_count,
                            SrCmdStats* stats) noexcept {
    if (stats) *stats = SrCmdStats{};
    if (!out_count) return SrCmdError::null_output;
    *out_count = 0;
    if (!dwords || dword_count == 0) return SrCmdError::null_input;
    if (!decode) return SrCmdError::null_decoder;
    if (!out && out_capacity > 0) return SrCmdError::null_output;

    Rect viewport{};
    Rect scissor{};
    std::uint32_t bound_texture_dim = 0;
    bool rt_bound = false;
    std::size_t emitted = 0;
    std::size_t pos = 0;

    auto fail = [&](SrCmdError e) {
        *out_count = 0;  // fail closed: no partial frame
        return e;
    };

    while (pos < dword_count) {
        const SrCmdDecodeResult r =
            decode(dwords + pos, dword_count - pos, decode_user);
        if (!r.ok) return fail(SrCmdError::decoder_error);
        if (r.consumed_dwords == 0 ||
            r.consumed_dwords > dword_count - pos)
            return fail(SrCmdError::decoder_error);
        pos += r.consumed_dwords;
        if (stats) ++stats->packets;
        const SrCmdPacket& p = r.packet;

        switch (p.kind) {
            case SrCmdKind::unknown:
                return fail(SrCmdError::unknown_packet);
            case SrCmdKind::end_of_buffer:
                if (pos != dword_count) return fail(SrCmdError::truncated);
                *out_count = emitted;
                if (stats)
                    stats->draws_emitted =
                        static_cast<std::uint32_t>(emitted);
                return SrCmdError::none;
            case SrCmdKind::bind_render_target:
                rt_bound = true;
                break;
            case SrCmdKind::bind_texture:
                bound_texture_dim = p.texture_max_dim;
                break;
            case SrCmdKind::set_viewport:
            case SrCmdKind::set_scissor: {
                if (!valid_rect(p.x0, p.y0, p.x1, p.y1))
                    return fail(SrCmdError::bad_packet);
                Rect& target = p.kind == SrCmdKind::set_viewport
                                   ? viewport
                                   : scissor;
                target = {p.x0, p.y0, p.x1, p.y1};
                break;
            }
            case SrCmdKind::dispatch:
                if (stats) ++stats->dispatches;
                break;
            case SrCmdKind::draw: {
                if (!rt_bound) return fail(SrCmdError::bad_packet);
                if (!valid_rect(p.x0, p.y0, p.x1, p.y1))
                    return fail(SrCmdError::bad_packet);
                Rect clip{};
                Rect visible{};
                if (!intersect(viewport, scissor, &clip) ||
                    !intersect(clip, {p.x0, p.y0, p.x1, p.y1}, &visible)) {
                    if (stats) ++stats->draws_clipped;
                    break;
                }
                if (emitted >= out_capacity)
                    return fail(SrCmdError::output_too_small);
                SrDrawSample s;
                s.x0 = visible.x0;
                s.y0 = visible.y0;
                s.x1 = visible.x1;
                s.y1 = visible.y1;
                s.texture_max_dim = p.texture_max_dim != 0
                                        ? p.texture_max_dim
                                        : bound_texture_dim;
                s.motion = 0.0f;
                s.hud = p.hints_known && p.hud;
                s.transparent = !p.hints_known || p.transparent;
                out[emitted++] = s;
                break;
            }
        }
    }
    return fail(SrCmdError::truncated);  // no end_of_buffer
}

}  // namespace pne::gcn8
