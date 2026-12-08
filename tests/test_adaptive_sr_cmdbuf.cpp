// Host tests for the command-buffer parser contract.
// The fake decoder below uses a test-only script encoding; it is
// NOT the GNM/PM4 wire format (undocumented in this repo, pending
// hardware validation). It only drives the parser skeleton.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <limits>

#include "adaptive_sr_cmdbuf.h"

using namespace pne::gcn8;

namespace {

struct Script {
    const SrCmdPacket* packets;
    std::size_t count;
    std::size_t next = 0;
    bool fail_at_end = false;
};

SrCmdDecodeResult fake_decode(const std::uint32_t*, std::size_t remaining,
                              void* user) {
    auto* s = static_cast<Script*>(user);
    SrCmdDecodeResult r;
    if (s->next >= s->count || remaining == 0) return r;  // decoder error
    r.ok = true;
    r.consumed_dwords = 1;
    r.packet = s->packets[s->next++];
    return r;
}

SrCmdPacket pkt(SrCmdKind kind) {
    SrCmdPacket p;
    p.kind = kind;
    return p;
}

SrCmdPacket rect_pkt(SrCmdKind kind, float x0, float y0, float x1, float y1) {
    SrCmdPacket p = pkt(kind);
    p.x0 = x0; p.y0 = y0; p.x1 = x1; p.y1 = y1;
    return p;
}

SrCmdError run(Script& script, SrDrawSample* out, std::size_t cap,
               std::size_t* count, SrCmdStats* stats = nullptr) {
    // One dword per scripted packet in the fake encoding.
    static std::uint32_t dwords[64] = {};
    return parse_cmd_buffer(dwords, script.count, fake_decode, &script, out,
                            cap, count, stats);
}

}  // namespace

int main() {
    // Happy path: RT + texture bind + draw + dispatch + end.
    {
        SrCmdPacket pkts[] = {pkt(SrCmdKind::bind_render_target),
                              pkt(SrCmdKind::bind_texture),
                              rect_pkt(SrCmdKind::draw, 0, 0, 1, 1),
                              pkt(SrCmdKind::dispatch),
                              pkt(SrCmdKind::end_of_buffer)};
        pkts[1].texture_max_dim = 2048;
        pkts[2].hints_known = true;
        Script script{pkts, 5};
        SrDrawSample out[4];
        std::size_t count = 99;
        SrCmdStats stats;
        assert(run(script, out, 4, &count, &stats) == SrCmdError::none);
        assert(count == 1 && stats.draws_emitted == 1);
        assert(stats.dispatches == 1 && stats.packets == 5);
        assert(out[0].texture_max_dim == 2048);  // bound texture state
        assert(!out[0].hud && !out[0].transparent);

        // Integration: parsed draws feed importance accumulation.
        SrTileInput tiles[4] = {};
        assert(accumulate_draw_importance(out, count, 2, 2, tiles) ==
               SrDrawError::none);
        for (auto& t : tiles) assert(t.visibility == 1.0f);
    }

    // Viewport/scissor clip draw bounds; fully clipped draws drop.
    {
        SrCmdPacket pkts[] = {pkt(SrCmdKind::bind_render_target),
                              rect_pkt(SrCmdKind::set_scissor, 0, 0, 0.5f, 1),
                              rect_pkt(SrCmdKind::draw, 0, 0, 1, 1),
                              rect_pkt(SrCmdKind::draw, 0.6f, 0, 1, 1),
                              pkt(SrCmdKind::end_of_buffer)};
        Script script{pkts, 5};
        SrDrawSample out[4];
        std::size_t count = 0;
        SrCmdStats stats;
        assert(run(script, out, 4, &count, &stats) == SrCmdError::none);
        assert(count == 1 && out[0].x1 == 0.5f);
        assert(stats.draws_clipped == 1);
    }

    // Unknown hints are discounted, never credited as HUD/full detail.
    {
        SrCmdPacket pkts[] = {pkt(SrCmdKind::bind_render_target),
                              rect_pkt(SrCmdKind::draw, 0, 0, 1, 1),
                              pkt(SrCmdKind::end_of_buffer)};
        pkts[1].hud = true;  // but hints_known=false
        Script script{pkts, 3};
        SrDrawSample out[2];
        std::size_t count = 0;
        assert(run(script, out, 2, &count) == SrCmdError::none);
        assert(count == 1 && !out[0].hud && out[0].transparent);
    }

    // Fail-closed: unknown packet voids the whole frame.
    {
        SrCmdPacket pkts[] = {pkt(SrCmdKind::bind_render_target),
                              rect_pkt(SrCmdKind::draw, 0, 0, 1, 1),
                              pkt(SrCmdKind::unknown),
                              pkt(SrCmdKind::end_of_buffer)};
        Script script{pkts, 4};
        SrDrawSample out[4];
        std::size_t count = 99;
        assert(run(script, out, 4, &count) == SrCmdError::unknown_packet);
        assert(count == 0);
    }

    // Fail-closed: draw before RT, bad rect, NaN, missing end,
    // trailing data after end, output overflow.
    {
        SrDrawSample out[1];
        std::size_t count = 99;
        SrCmdPacket no_rt[] = {rect_pkt(SrCmdKind::draw, 0, 0, 1, 1),
                               pkt(SrCmdKind::end_of_buffer)};
        Script s1{no_rt, 2};
        assert(run(s1, out, 1, &count) == SrCmdError::bad_packet);
        assert(count == 0);

        SrCmdPacket bad[] = {pkt(SrCmdKind::bind_render_target),
                             rect_pkt(SrCmdKind::draw, 0, 0, 1.5f, 1),
                             pkt(SrCmdKind::end_of_buffer)};
        Script s2{bad, 3};
        assert(run(s2, out, 1, &count) == SrCmdError::bad_packet);

        SrCmdPacket nan_pkt[] = {pkt(SrCmdKind::bind_render_target),
                                 rect_pkt(SrCmdKind::draw, 0, 0, 1, 1),
                                 pkt(SrCmdKind::end_of_buffer)};
        nan_pkt[1].x1 = std::numeric_limits<float>::quiet_NaN();
        Script s3{nan_pkt, 3};
        assert(run(s3, out, 1, &count) == SrCmdError::bad_packet);

        SrCmdPacket no_end[] = {pkt(SrCmdKind::bind_render_target)};
        Script s4{no_end, 1};
        assert(run(s4, out, 1, &count) == SrCmdError::truncated);

        SrCmdPacket trailing[] = {pkt(SrCmdKind::end_of_buffer),
                                  pkt(SrCmdKind::dispatch)};
        Script s5{trailing, 2};
        assert(run(s5, out, 1, &count) == SrCmdError::truncated);

        SrCmdPacket many[] = {pkt(SrCmdKind::bind_render_target),
                              rect_pkt(SrCmdKind::draw, 0, 0, 1, 1),
                              rect_pkt(SrCmdKind::draw, 0, 0, 1, 1),
                              pkt(SrCmdKind::end_of_buffer)};
        Script s6{many, 4};
        assert(run(s6, out, 1, &count) == SrCmdError::output_too_small);
        assert(count == 0);
    }

    // Null/error paths.
    {
        SrDrawSample out[1];
        std::size_t count = 99;
        std::uint32_t dw[1] = {0};
        assert(parse_cmd_buffer(nullptr, 1, fake_decode, nullptr, out, 1,
                                &count, nullptr) == SrCmdError::null_input);
        assert(parse_cmd_buffer(dw, 1, nullptr, nullptr, out, 1, &count,
                                nullptr) == SrCmdError::null_decoder);
        assert(parse_cmd_buffer(dw, 1, fake_decode, nullptr, out, 1,
                                nullptr, nullptr) ==
               SrCmdError::null_output);
    }

    std::printf("adaptive_sr_cmdbuf: all tests passed\n");
    return 0;
}
