#ifndef PNE_GCN8_ADAPTIVE_SR_CMDBUF_H
#define PNE_GCN8_ADAPTIVE_SR_CMDBUF_H

#include <cstddef>
#include <cstdint>

#include "adaptive_sr_draw_importance.h"

namespace pne::gcn8 {

// Host-side contract for command-buffer observation
// (docs/ADAPTIVE_SUPER_RESOLUTION.md, GoldHEN layer 2): turn a draw
// command buffer into SrDrawSample records for draw-importance
// scoring and, across frames, prediction history.
//
// What is evidenced today: the GoldHEN plugin hooks
// sceGnmSubmitAndFlipCommandBuffers and receives DCB/CCB GPU
// addresses + sizes (platform/ps4/goldhen/plugin/main.c). What is
// NOT evidenced in this repo: the PM4 packet layout/opcodes inside
// those buffers, descriptor formats, or that the GPU addresses may
// be read as CPU memory (the plugin README forbids dereferencing
// them). So this header deliberately does NOT decode any wire
// format. It pins the parser skeleton around a caller-supplied
// decoder: a future hardware-validated decoder classifies packets
// into SrCmdPacket records, and this code owns framing validation,
// viewport/scissor/texture state, and fail-closed semantics.
//
// Fail-closed rule (per the design doc): unknown packet, decoder
// error, malformed fields, or a buffer that does not end cleanly
// invalidates the WHOLE frame -- zero draws are emitted, never a
// partial guess. The caller then falls back to plain flip /
// frame-diff estimation for that frame.

enum class SrCmdKind {
    unknown,             // decoder could not classify: fatal
    draw,
    dispatch,            // compute work: counted, not emitted
    bind_render_target,  // draws before any RT bind are malformed
    bind_texture,        // sets texture_max_dim for later draws
    set_viewport,        // rect in normalized screen coords
    set_scissor,         // rect in normalized screen coords
    end_of_buffer,       // must be the final packet
};

// One classified packet, as produced by a decoder. Bounds are
// normalized screen coordinates; the parser validates them
// (finite, ordered, inside [0,1]) instead of clamping, because a
// decoder producing out-of-range bounds is misaligned, not sloppy.
struct SrCmdPacket {
    SrCmdKind kind = SrCmdKind::unknown;
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    // bind_texture: largest bound texture dimension (texels).
    // draw: per-draw override; 0 = use the bound texture state.
    std::uint32_t texture_max_dim = 0;
    bool hud = false;
    bool transparent = false;
    // False when the decoder cannot tell HUD/transparent apart.
    // Unknown hints are discounted (treated as transparent, never
    // as HUD) rather than credited at full detail.
    bool hints_known = false;
};

struct SrCmdDecodeResult {
    bool ok = false;  // false = decoder error / truncated packet
    std::uint32_t consumed_dwords = 0;
    SrCmdPacket packet;
};

// Decoder callback: classify the packet at the head of `dwords`
// (remaining_dwords available). Must report 1..remaining_dwords
// consumed on success. The real GNM/PM4 decoder does not exist
// yet; tests drive this with a fake, test-only encoding that is
// NOT a claim about the hardware format.
using SrCmdDecodeFn = SrCmdDecodeResult (*)(const std::uint32_t* dwords,
                                            std::size_t remaining_dwords,
                                            void* user);

enum class SrCmdError {
    none,
    null_input,
    null_decoder,
    null_output,
    output_too_small,
    unknown_packet,
    decoder_error,
    bad_packet,   // malformed fields / illegal state transition
    truncated,    // buffer ended without end_of_buffer, or trailing data
};

struct SrCmdStats {
    std::uint32_t packets = 0;
    std::uint32_t draws_emitted = 0;
    std::uint32_t draws_clipped = 0;  // fully outside viewport/scissor
    std::uint32_t dispatches = 0;
};

// Parse one command buffer into draw samples. On any error
// *out_count is 0 (no partial frame). Emitted samples have
// motion=0: motion is a cross-frame estimate the caller fills in
// from draw-bounds history before importance accumulation.
SrCmdError parse_cmd_buffer(const std::uint32_t* dwords,
                            std::size_t dword_count,
                            SrCmdDecodeFn decode, void* decode_user,
                            SrDrawSample* out, std::size_t out_capacity,
                            std::size_t* out_count,
                            SrCmdStats* stats) noexcept;

}  // namespace pne::gcn8

#endif
