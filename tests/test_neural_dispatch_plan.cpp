#include "neural_dispatch_plan.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace pne::gcn8;

namespace {

std::uint32_t bit(NeuralDispatchBlocker blocker) {
    return static_cast<std::uint32_t>(blocker);
}

// Evidence with every gate positively established (host fiction
// for arithmetic; on device none of this is proven yet).
NeuralDispatchEvidence full_evidence() {
    NeuralDispatchEvidence ev{};
    ev.weights_present = true;
    ev.weights_bytes = 147683778ull;  // packed payload, weight_loader.h
    ev.weights_resident_qualified = true;
    ev.descriptor_qualified = true;
    ev.embedded_shader_count = kExpectedEmbeddedShaders;
    ev.shader_code_bytes = 15460;  // embedded .sb code total
    ev.scratch_clear = true;
    ev.pixels_coherent = true;
    ev.audited_export_verified = true;
    SubmitGateEvidence gate{};
    gate.preflight_green = true;
    gate.activation_confirmed = true;
    gate.scratch_clear = true;
    gate.arena_qualified = true;
    gate.fence_qualified = true;
    gate.submits_allowed = true;
    gate.hook_reentrancy_proven = true;
    gate.flip_ordering_proven = true;
    gate.queue_full_fallback_proven = true;
    SubmitFlightGuard guard{};
    ev.submit_gate = evaluate_submit_gate(gate, guard);
    GpuProbeSteps steps{};
    steps.resolved_mask = kGpuProbeSymAll;
    steps.submits_allowed = 1;
    steps.alloc_result = steps.map_result = 0;
    steps.cpu_rw_ok = true;
    steps.submit_result = steps.submit_done_result = 0;
    steps.label_seen = true;
    ev.probe = evaluate_gpu_probe(steps);
    return ev;
}

NeuralDispatchRequest base_request(const SrTileDecision* decisions,
                                   std::size_t count) {
    NeuralDispatchRequest req{};
    req.frame_width = 1920;
    req.frame_height = 1080;
    req.tile_width = 64;
    req.tile_height = 64;
    req.decisions = decisions;
    req.decision_count = count;
    std::size_t blocks = 0;
    req.blocks = neural_template_blocks(&blocks);
    req.block_count = blocks;
    req.channels = 32;
    req.cmdbuf_capacity_dwords = 1u << 20;
    req.evidence = full_evidence();
    return req;
}

}  // namespace

int main() {
    // Template order: 14 ordered neural kernels (13 stages +
    // upsample), not 19 -- the other 5 embedded entries are
    // single kernels with no evidenced per-tile order.
    std::size_t block_count = 0;
    const StageBlock* blocks = neural_template_blocks(&block_count);
    assert(block_count == 6);
    const char* expected[] = {
        "block_input_s1",     "block_input_s2",   "block_fused_s1",
        "block_fused_s2",     "block_fused_s3",   "block_split_512_s1",
        "block_split_512_s2", "block_split_512_s3", "block_vit_s1",
        "block_vit_s2",       "block_vit_s3",     "block_upsample",
        "block_final_s1",     "block_final_s2",
    };
    std::size_t at = 0;
    for (std::size_t i = 0; i < block_count; ++i) {
        const StageSequence* seq = stage_sequence_for(blocks[i]);
        assert(seq != nullptr);
        for (std::uint8_t s = 0; s < seq->stage_count; ++s, ++at)
            assert(std::strcmp(seq->stages[s].shader_name,
                               expected[at]) == 0);
    }
    assert(at == kNeuralTemplateStages && at == 14);

    // 1080p, 64x64 tiles: 30x17 = 510 tiles, all x4.
    std::vector<SrTileDecision> decisions(510);
    for (auto& d : decisions) d.scale = SrScale::x4;
    std::vector<NeuralTileDispatch> tiles(510);
    NeuralDispatchPlan plan{};
    NeuralDispatchRequest req = base_request(decisions.data(), 510);
    assert(build_neural_dispatch_plan(req, tiles.data(), tiles.size(),
                                      &plan) ==
           NeuralDispatchError::none);
    // Full evidence + 20 embedded still cannot dispatch: the
    // template pass names block_upsample, semantically
    // incomplete. Budget arithmetic below stays visible.
    assert(!plan.ready && !plan.skip_neural_pass);
    assert(plan.blockers ==
           bit(NeuralDispatchBlocker::shader_semantics_incomplete));
    assert(plan.grid_w == 30 && plan.grid_h == 17);
    assert(plan.tile_count == 510 && plan.neural_tiles == 510);
    assert(plan.stages_per_pass == 14 && plan.total_passes == 510);
    assert(plan.dispatch_count == 510ull * 14);
    assert(plan.inter_dispatch_fences == plan.dispatch_count - 1);
    // 41 dwords/dispatch + 13 fence pair between + final EOP 6.
    assert(plan.submission_valid);
    assert(plan.submission.total_dwords ==
           7140u * 41 + 7139u * 13 + 6);
    assert(plan.cmdbuf_bytes == plan.submission.dcb_size_bytes);
    // Arena: cmdbuf + embedded code + one table/shader + intermediates
    // (vit worst: (1+3) planes * 4096 * 32ch * 4B = 2 MiB),
    // garlic, 2 MiB-aligned total. Weights stay outside.
    assert(plan.code_bytes == 15460);
    assert(plan.table_bytes ==
           static_cast<std::uint64_t>(kExpectedEmbeddedShaders) * 4096);
    assert(plan.intermediate_bytes == 4ull * 4096 * 32 * 4);
    assert(plan.arena_valid && plan.arena.memory_type == 3);
    assert(plan.arena.total_bytes == 4ull * 1024 * 1024);
    assert(plan.weights_bytes == 147683778ull);
    // Full tile grid 8x8 groups; bottom edge tile clipped to
    // 1080 - 16*64 = 56 px -> 7 groups.
    assert(tiles[0].input_groups_x == 8 && tiles[0].input_groups_y == 8);
    assert(tiles[0].dispatch_count == 14 && tiles[0].passes == 1);
    assert(tiles[509].tile_x == 29 && tiles[509].tile_y == 16);
    assert(tiles[509].height == 56 && tiles[509].input_groups_y == 7);

    // Mixed decisions: cache/fallback free, x16 chained = 2
    // passes. 128x64 frame, 64x64 tiles -> 2 tiles.
    SrTileDecision mixed[2]{};
    mixed[0].scale = SrScale::x16;
    mixed[1].scale = SrScale::x4;
    mixed[1].from_cache = true;
    NeuralTileDispatch mixed_tiles[2]{};
    req = base_request(mixed, 2);
    req.frame_width = 128;
    req.frame_height = 64;
    assert(build_neural_dispatch_plan(req, mixed_tiles, 2, &plan) ==
           NeuralDispatchError::none);
    assert(plan.neural_tiles == 1 && plan.cached_tiles == 1);
    assert(plan.total_passes == 2 && plan.dispatch_count == 28);
    assert(mixed_tiles[0].passes == 2 &&
           mixed_tiles[0].dispatch_count == 28);
    assert(mixed_tiles[1].passes == 0 &&
           mixed_tiles[1].dispatch_count == 0);

    // All fallback: skip, no arena/cmdbuf blockers, not ready.
    SrTileDecision plain[2]{};
    req = base_request(plain, 2);
    req.frame_width = 128;
    req.frame_height = 64;
    assert(build_neural_dispatch_plan(req, mixed_tiles, 2, &plan) ==
           NeuralDispatchError::none);
    assert(plan.skip_neural_pass && !plan.ready);
    assert(plan.dispatch_count == 0);
    assert(plan.blockers ==
           bit(NeuralDispatchBlocker::shader_semantics_incomplete));
    assert(!plan.arena_valid && !plan.submission_valid);

    // Default evidence (today on device): every named blocker,
    // budget still computed so the cost stays visible.
    req = base_request(decisions.data(), 510);
    req.evidence = NeuralDispatchEvidence{};
    assert(build_neural_dispatch_plan(req, tiles.data(), tiles.size(),
                                      &plan) ==
           NeuralDispatchError::none);
    assert(!plan.ready && !plan.skip_neural_pass);
    assert(plan.blockers & bit(NeuralDispatchBlocker::weights_absent));
    assert(plan.blockers &
           bit(NeuralDispatchBlocker::descriptor_unqualified));
    assert(plan.blockers & bit(NeuralDispatchBlocker::probe_unproven));
    assert(plan.blockers & bit(NeuralDispatchBlocker::shaders_incomplete));
    assert(plan.blockers & bit(NeuralDispatchBlocker::scratch_blocked));
    assert(plan.blockers &
           bit(NeuralDispatchBlocker::submit_gate_blocked));
    // Hook bits only when the gate verdict carries them.
    assert(!(plan.blockers &
             bit(NeuralDispatchBlocker::hook_submit_unproven)));
    assert(plan.dispatch_count == 7140 && plan.submission_valid);
    // code_bytes 0 -> arena cannot be built.
    assert(plan.blockers & bit(NeuralDispatchBlocker::arena_unqualified));

    // Weights present but not resident + hook unproven, named.
    req = base_request(decisions.data(), 510);
    req.evidence.weights_resident_qualified = false;
    SubmitGateEvidence gate{};
    gate.preflight_green = true;
    gate.activation_confirmed = true;
    gate.scratch_clear = true;
    gate.arena_qualified = true;
    gate.fence_qualified = true;
    gate.submits_allowed = true;  // hook trio stays unproven
    SubmitFlightGuard guard{};
    req.evidence.submit_gate = evaluate_submit_gate(gate, guard);
    assert(build_neural_dispatch_plan(req, tiles.data(), tiles.size(),
                                      &plan) ==
           NeuralDispatchError::none);
    assert(plan.blockers &
           bit(NeuralDispatchBlocker::weights_not_resident));
    assert(!(plan.blockers & bit(NeuralDispatchBlocker::weights_absent)));
    assert(plan.blockers &
           bit(NeuralDispatchBlocker::hook_submit_unproven));
    assert(plan.submit_blockers ==
           (static_cast<std::uint32_t>(
                SubmitBlocker::hook_reentrancy_unproven) |
            static_cast<std::uint32_t>(
                SubmitBlocker::flip_ordering_unproven) |
            static_cast<std::uint32_t>(
                SubmitBlocker::queue_full_fallback_unproven)));

    // Cmdbuf too small: causal blocker, arena not blamed.
    req = base_request(decisions.data(), 510);
    req.cmdbuf_capacity_dwords = 1000;
    assert(build_neural_dispatch_plan(req, tiles.data(), tiles.size(),
                                      &plan) ==
           NeuralDispatchError::none);
    assert(plan.blockers & bit(NeuralDispatchBlocker::cmdbuf_too_small));
    assert(!(plan.blockers &
             bit(NeuralDispatchBlocker::arena_unqualified)));
    assert(!plan.ready && !plan.submission_valid);

    // Intermediates over the arena cap (1024 channels: vit
    // 4 planes * 4096 * 1024 * 4B = 64 MiB before cmdbuf).
    req = base_request(decisions.data(), 510);
    req.channels = 1024;
    assert(build_neural_dispatch_plan(req, tiles.data(), tiles.size(),
                                      &plan) ==
           NeuralDispatchError::none);
    assert(plan.intermediate_bytes == 64ull * 1024 * 1024);
    assert(plan.blockers & bit(NeuralDispatchBlocker::arena_unqualified));
    assert(!plan.ready);

    // Fail-closed inputs.
    req = base_request(decisions.data(), 510);
    assert(build_neural_dispatch_plan(req, tiles.data(), tiles.size(),
                                      nullptr) ==
           NeuralDispatchError::null_output);
    assert(build_neural_dispatch_plan(req, nullptr, 0, &plan) ==
           NeuralDispatchError::null_output);
    assert(build_neural_dispatch_plan(req, tiles.data(), 10, &plan) ==
           NeuralDispatchError::output_too_small);
    assert(plan.tile_count == 510 && plan.dispatch_count == 7140);
    req.decision_count = 509;
    assert(build_neural_dispatch_plan(req, tiles.data(), tiles.size(),
                                      &plan) ==
           NeuralDispatchError::decision_count_mismatch);
    req = base_request(decisions.data(), 510);
    req.channels = 0;
    assert(build_neural_dispatch_plan(req, tiles.data(), tiles.size(),
                                      &plan) ==
           NeuralDispatchError::bad_channels);
    req = base_request(decisions.data(), 510);
    req.blocks = nullptr;
    assert(build_neural_dispatch_plan(req, tiles.data(), tiles.size(),
                                      &plan) ==
           NeuralDispatchError::bad_blocks);
    req = base_request(decisions.data(), 510);
    req.frame_width = 0;
    assert(build_neural_dispatch_plan(req, tiles.data(), tiles.size(),
                                      &plan) ==
           NeuralDispatchError::bad_geometry);
    // 4K at 64x64 = 60x34 = 2040 tiles, inside the 4096 cap;
    // 8K exceeds it.
    std::vector<SrTileDecision> uhd(2040);
    for (auto& d : uhd) d.scale = SrScale::x4;
    std::vector<NeuralTileDispatch> uhd_tiles(2040);
    req = base_request(uhd.data(), 2040);
    req.frame_width = 3840;
    req.frame_height = 2160;
    assert(build_neural_dispatch_plan(req, uhd_tiles.data(),
                                      uhd_tiles.size(), &plan) ==
           NeuralDispatchError::none);
    assert(plan.grid_w == 60 && plan.grid_h == 34);
    assert(plan.dispatch_count == 2040ull * 14);
    req.frame_width = 7680;
    req.frame_height = 4320;
    assert(build_neural_dispatch_plan(req, uhd_tiles.data(),
                                      uhd_tiles.size(), &plan) ==
           NeuralDispatchError::too_many_tiles);

    // Blocker names for logging.
    assert(std::strcmp(neural_dispatch_blocker_string(
                           bit(NeuralDispatchBlocker::weights_absent)),
                       "weights_absent") == 0);
    assert(std::strcmp(neural_dispatch_blocker_string(
                           bit(NeuralDispatchBlocker::
                                   shader_semantics_incomplete)),
                       "shader_semantics_incomplete") == 0);
    assert(std::strcmp(neural_dispatch_blocker_string(0), "none") == 0);
    assert(std::strcmp(neural_dispatch_blocker_string(1u << 31),
                       "unknown") == 0);

    std::printf("neural_dispatch_plan ok\n");
    return 0;
}
