#include "neural_dispatch_plan.h"

namespace pne::gcn8 {
namespace {

const StageBlock kTemplateBlocks[] = {
    StageBlock::input, StageBlock::fused, StageBlock::split_512,
    StageBlock::vit,   StageBlock::upsample, StageBlock::final,
};

std::uint32_t passes_for(SrScale scale, bool from_cache) noexcept {
    if (from_cache) return 0;
    switch (scale) {
        case SrScale::fallback: return 0;
        case SrScale::x1:
        case SrScale::x2:
        case SrScale::x4: return 1;
        case SrScale::x8:
        case SrScale::x16: return 2;  // chained models
    }
    return 0;
}

std::uint32_t ceil_div(std::uint32_t a, std::uint32_t b) noexcept {
    return (a + b - 1) / b;
}

std::uint32_t bit(NeuralDispatchBlocker blocker) noexcept {
    return static_cast<std::uint32_t>(blocker);
}

}  // namespace

const StageBlock* neural_template_blocks(std::size_t* count) noexcept {
    if (count) *count = sizeof(kTemplateBlocks) / sizeof(kTemplateBlocks[0]);
    return kTemplateBlocks;
}

NeuralDispatchError build_neural_dispatch_plan(
    const NeuralDispatchRequest& request,
    NeuralTileDispatch* tile_output, std::size_t tile_capacity,
    NeuralDispatchPlan* plan_out) noexcept {
    if (!plan_out) return NeuralDispatchError::null_output;
    *plan_out = NeuralDispatchPlan{};
    NeuralDispatchPlan& plan = *plan_out;
    const NeuralDispatchEvidence& ev = request.evidence;
    plan.weights_bytes = ev.weights_bytes;
    plan.submit_blockers = ev.submit_gate.blockers;
    plan.probe_blockers = ev.probe.blockers;

    if (!request.frame_width || !request.frame_height ||
        !request.tile_width || !request.tile_height)
        return NeuralDispatchError::bad_geometry;
    plan.grid_w = ceil_div(request.frame_width, request.tile_width);
    plan.grid_h = ceil_div(request.frame_height, request.tile_height);
    const std::uint64_t tiles =
        static_cast<std::uint64_t>(plan.grid_w) * plan.grid_h;
    if (tiles > kMaxSrTiles) return NeuralDispatchError::too_many_tiles;
    plan.tile_count = static_cast<std::uint32_t>(tiles);
    if (!request.decisions) return NeuralDispatchError::null_input;
    if (request.decision_count != tiles)
        return NeuralDispatchError::decision_count_mismatch;
    if (!request.blocks || request.block_count == 0 ||
        request.block_count > kMaxNeuralBlocks ||
        !validate_all_stage_sequences())
        return NeuralDispatchError::bad_blocks;

    // Ordered stages per pass from the single source of truth.
    std::uint64_t stages = 0;
    for (std::size_t i = 0; i < request.block_count; ++i) {
        const StageSequence* seq = stage_sequence_for(request.blocks[i]);
        if (!seq) return NeuralDispatchError::bad_blocks;
        stages += seq->stage_count;
    }
    plan.stages_per_pass = static_cast<std::uint32_t>(stages);

    // Per-tile work; summary is filled even when the caller's
    // tile storage is too small (build_stage_plan precedent).
    for (std::uint32_t i = 0; i < plan.tile_count; ++i) {
        const SrTileDecision& decision = request.decisions[i];
        const std::uint32_t passes =
            passes_for(decision.scale, decision.from_cache);
        if (decision.from_cache)
            ++plan.cached_tiles;
        else if (passes == 0)
            ++plan.fallback_tiles;
        else
            ++plan.neural_tiles;
        plan.total_passes += passes;
        if (tile_output && i < tile_capacity) {
            NeuralTileDispatch& tile = tile_output[i];
            tile = NeuralTileDispatch{};
            tile.tile_index = i;
            tile.tile_x = i % plan.grid_w;
            tile.tile_y = i / plan.grid_w;
            tile.pixel_x = tile.tile_x * request.tile_width;
            tile.pixel_y = tile.tile_y * request.tile_height;
            const std::uint32_t remain_w =
                request.frame_width - tile.pixel_x;
            const std::uint32_t remain_h =
                request.frame_height - tile.pixel_y;
            tile.width = remain_w < request.tile_width
                             ? remain_w
                             : request.tile_width;
            tile.height = remain_h < request.tile_height
                              ? remain_h
                              : request.tile_height;
            tile.scale = decision.scale;
            tile.from_cache = decision.from_cache;
            tile.passes = passes;
            tile.input_groups_x = ceil_div(tile.width, kNeuralLocalSize);
            tile.input_groups_y = ceil_div(tile.height, kNeuralLocalSize);
            tile.dispatch_count = passes * plan.stages_per_pass;
        }
    }
    plan.dispatch_count =
        static_cast<std::uint64_t>(plan.total_passes) *
        plan.stages_per_pass;
    plan.skip_neural_pass = plan.dispatch_count == 0;
    plan.inter_dispatch_fences =
        plan.dispatch_count ? plan.dispatch_count - 1 : 0;

    // Gate blockers, named and fail-closed. Evidence blockers
    // are reported even on a skip frame (they describe the
    // path, not this frame); arena/cmdbuf blockers only when
    // there is work to budget.
    std::uint32_t blockers = 0;
    if (!ev.weights_present || ev.weights_bytes == 0)
        blockers |= bit(NeuralDispatchBlocker::weights_absent);
    else if (!ev.weights_resident_qualified)
        blockers |= bit(NeuralDispatchBlocker::weights_not_resident);
    if (!ev.descriptor_qualified)
        blockers |= bit(NeuralDispatchBlocker::descriptor_unqualified);
    const std::uint32_t hook_bits =
        static_cast<std::uint32_t>(SubmitBlocker::hook_reentrancy_unproven) |
        static_cast<std::uint32_t>(SubmitBlocker::flip_ordering_unproven) |
        static_cast<std::uint32_t>(
            SubmitBlocker::queue_full_fallback_unproven);
    if (ev.submit_gate.blockers & hook_bits)
        blockers |= bit(NeuralDispatchBlocker::hook_submit_unproven);
    const std::uint32_t proven_needed = kGpuProbeProvenArena |
                                        kGpuProbeProvenSubmit |
                                        kGpuProbeProvenFence;
    if ((ev.probe.proven_mask & proven_needed) != proven_needed)
        blockers |= bit(NeuralDispatchBlocker::probe_unproven);
    if (ev.embedded_shader_count != kExpectedEmbeddedShaders ||
        ev.shader_code_bytes == 0)
        blockers |= bit(NeuralDispatchBlocker::shaders_incomplete);
    if (!stage_semantics_complete(request.blocks,
                                  request.block_count))
        blockers |=
            bit(NeuralDispatchBlocker::shader_semantics_incomplete);
    if (!ev.pixels_coherent)
        blockers |= bit(NeuralDispatchBlocker::pixels_unproven);
    if (!ev.audited_export_verified)
        blockers |= bit(NeuralDispatchBlocker::export_unverified);
    if (!ev.scratch_clear)
        blockers |= bit(NeuralDispatchBlocker::scratch_blocked);
    if (!ev.submit_gate.may_submit_own_dcb ||
        ev.submit_gate.blockers != 0)
        blockers |= bit(NeuralDispatchBlocker::submit_gate_blocked);

    if (!plan.skip_neural_pass) {
        // Intermediates: largest tile, max over blocks of
        // binding 11 + 12, reused sequentially across tiles.
        const std::uint64_t spatial =
            static_cast<std::uint64_t>(request.tile_width) *
            request.tile_height;
        if (spatial > 0xffffffffull) return NeuralDispatchError::overflow;
        std::uint64_t intermediates = 0;
        for (std::size_t i = 0; i < request.block_count; ++i) {
            const StageSequence* seq =
                stage_sequence_for(request.blocks[i]);
            const std::size_t b11 = intermediate_buffer_bytes(
                seq, 11, static_cast<std::uint32_t>(spatial),
                request.channels);
            const std::size_t b12 = intermediate_buffer_bytes(
                seq, 12, static_cast<std::uint32_t>(spatial),
                request.channels);
            if (!b11 || !b12) return NeuralDispatchError::bad_channels;
            const std::uint64_t both =
                static_cast<std::uint64_t>(b11) + b12;
            if (both > intermediates) intermediates = both;
        }
        plan.intermediate_bytes = intermediates;

        // Whole-frame stream budget from the device layer:
        // 41 dwords/dispatch, EOP+WaitMem between, final EOP.
        // Scratch is gated above, so size with scratch clear;
        // the arithmetic must stay visible while blocked.
        if (plan.dispatch_count > 0xffffffffull)
            return NeuralDispatchError::overflow;
        const GnmDeviceError sub_err = build_submission_plan(
            static_cast<std::uint32_t>(plan.dispatch_count),
            request.cmdbuf_capacity_dwords, /*scratch_bytes_max=*/0,
            /*scratch_qualified=*/false, &plan.submission);
        plan.submission_valid = sub_err == GnmDeviceError::none;
        if (!plan.submission_valid)
            blockers |= bit(NeuralDispatchBlocker::cmdbuf_too_small);

        plan.cmdbuf_bytes = plan.submission.dcb_size_bytes;
        plan.code_bytes = ev.shader_code_bytes;
        if (ev.embedded_shader_count &&
            request.table_bytes_per_shader >
                ~0ull / ev.embedded_shader_count)
            return NeuralDispatchError::overflow;
        plan.table_bytes = request.table_bytes_per_shader *
                           ev.embedded_shader_count;
        DeviceArenaRequest arena_req{};
        arena_req.cmdbuf_bytes = plan.cmdbuf_bytes;
        arena_req.code_bytes = plan.code_bytes;
        arena_req.table_bytes = plan.table_bytes;
        arena_req.staging_bytes = plan.intermediate_bytes;
        // A too-small cmdbuf leaves cmdbuf_bytes 0, which the
        // arena builder also rejects; report arena only when
        // the stream itself fit, so each blocker stays causal.
        if (plan.submission_valid) {
            const GnmDeviceError arena_err =
                build_device_arena(arena_req, &plan.arena);
            plan.arena_valid = arena_err == GnmDeviceError::none;
            if (!plan.arena_valid)
                blockers |= bit(NeuralDispatchBlocker::arena_unqualified);
        }
    }

    plan.blockers = blockers;
    plan.ready = !plan.skip_neural_pass && blockers == 0 &&
                 plan.submission_valid && plan.arena_valid;
    if (!tile_output) return NeuralDispatchError::null_output;
    if (tile_capacity < plan.tile_count)
        return NeuralDispatchError::output_too_small;
    return NeuralDispatchError::none;
}

const char* neural_dispatch_blocker_string(
    std::uint32_t single_bit) noexcept {
    switch (static_cast<NeuralDispatchBlocker>(single_bit)) {
        case NeuralDispatchBlocker::none: return "none";
        case NeuralDispatchBlocker::weights_absent:
            return "weights_absent";
        case NeuralDispatchBlocker::weights_not_resident:
            return "weights_not_resident";
        case NeuralDispatchBlocker::descriptor_unqualified:
            return "descriptor_unqualified";
        case NeuralDispatchBlocker::hook_submit_unproven:
            return "hook_submit_unproven";
        case NeuralDispatchBlocker::probe_unproven:
            return "probe_unproven";
        case NeuralDispatchBlocker::shaders_incomplete:
            return "shaders_incomplete";
        case NeuralDispatchBlocker::scratch_blocked:
            return "scratch_blocked";
        case NeuralDispatchBlocker::arena_unqualified:
            return "arena_unqualified";
        case NeuralDispatchBlocker::cmdbuf_too_small:
            return "cmdbuf_too_small";
        case NeuralDispatchBlocker::submit_gate_blocked:
            return "submit_gate_blocked";
        case NeuralDispatchBlocker::shader_semantics_incomplete:
            return "shader_semantics_incomplete";
        case NeuralDispatchBlocker::pixels_unproven:
            return "pixels_unproven";
        case NeuralDispatchBlocker::export_unverified:
            return "export_unverified";
    }
    return "unknown";
}

const char* neural_dispatch_error_string(
    NeuralDispatchError error) noexcept {
    switch (error) {
        case NeuralDispatchError::none: return "none";
        case NeuralDispatchError::null_input: return "null_input";
        case NeuralDispatchError::null_output: return "null_output";
        case NeuralDispatchError::output_too_small:
            return "output_too_small";
        case NeuralDispatchError::bad_geometry: return "bad_geometry";
        case NeuralDispatchError::too_many_tiles: return "too_many_tiles";
        case NeuralDispatchError::decision_count_mismatch:
            return "decision_count_mismatch";
        case NeuralDispatchError::bad_blocks: return "bad_blocks";
        case NeuralDispatchError::bad_channels: return "bad_channels";
        case NeuralDispatchError::overflow: return "overflow";
    }
    return "unknown";
}

}  // namespace pne::gcn8
