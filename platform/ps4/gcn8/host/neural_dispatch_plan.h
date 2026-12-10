#ifndef PNE_GCN8_NEURAL_DISPATCH_PLAN_H
#define PNE_GCN8_NEURAL_DISPATCH_PLAN_H

#include <cstddef>
#include <cstdint>

#include "adaptive_sr_scheduler.h"
#include "gnm_device_layer.h"
#include "gnm_gpu_probe.h"
#include "gnm_submit_gate.h"
#include "plugin_runtime_contract.h"  // kExpectedEmbeddedShaders

namespace pne::gcn8 {

// Host-side neural tile dispatch plan: the missing join between
// the adaptive-SR tile scheduler (which tiles, at which scale),
// the stage sequence (which kernels, in which order, ping-pong
// bindings 11 <-> 12), the GNM CS backend budget (41 cmdbuf
// dwords per dispatch), the device layer (garlic arena, EOP
// fence + WaitMem between dispatches, final EOP) and the
// existing gates (scratch, hook submit, GPU probe). It plans
// only: it issues nothing, invents no PM4/GNM ABI beyond the
// evidenced budgets in gnm_cs_backend.h / gnm_device_layer.h,
// and never writes a display buffer -- the output tile target
// is exactly what the unqualified descriptor blocker names.
//
// Stage order, honestly scoped: the embedded .sb entries
// (kExpectedEmbeddedShaders; 19 at d9078cb) are NOT that many
// neural stages. They are the 13 redesigned stage kernels +
// block_upsample + single kernels (gemm_*, e4m3_*, ...;
// shader_binaries.h). The ordered neural kernels are therefore
// 14, and even those are block *kinds*: the real model graph
// repeats kinds per manifest node (block_graph.h, 106 nodes),
// so the caller supplies the block list in graph order, exactly
// as build_stage_plan already requires. The embedded count
// still drives the arena code/table budget (every embedded shader's
// code and one indirect table per embedded shader, reused
// across tiles) and the shaders_incomplete blocker. The 5
// single kernels are not ordered into the pass: no evidence in
// this repo places them per tile, and inventing that order
// would be fabrication.
//
// Template pass (budgeting/tests only, NOT the model graph):
// one of each kind in stage_sequence order --
//   block_input_s1, block_input_s2,
//   block_fused_s1, block_fused_s2, block_fused_s3,
//   block_split_512_s1, block_split_512_s2, block_split_512_s3,
//   block_vit_s1, block_vit_s2, block_vit_s3,
//   block_upsample,
//   block_final_s1, block_final_s2
// = 14 dispatches per tile-pass. Chained scales (x8/x16) run
// the pass twice per tile (stage_sequence.h sr_stage_work).
//
// Execution shape assumed by the budget, stated so device
// evidence can replace it: tiles run sequentially through all
// stages, so the binding-11/12 intermediates are sized once
// for the largest tile and reused, while the command buffer
// holds every dispatch of the frame with an EOP fence +
// WaitMem between consecutive dispatches (the evidenced
// build_submission_plan pattern) and a final EOP the CPU
// polls. Weights are resident outside this arena: the packed
// payload alone is 147,683,778 bytes (weight_loader.h), over
// the device layer's 64 MiB arena sanity cap, so folding them
// in would fail closed for the wrong reason; their residency
// is its own named blocker instead.
//
// Bridge integration point (not wired here; nr_runtime_bridge.*
// is owned elsewhere): a sibling of
// pne_nr_runtime_gpu_enhance_plan, called after
// pne_nr_runtime_prepare() (embedded count + summed code_bytes
// + scratch verdict) and pne_nr_runtime_gpu_probe_report()
// (probe verdict), feeding scheduler decisions for the captured
// surface and the manifest block list. Only ready==true may
// proceed, and only under the existing submit single-flight
// guard; today ready stays false and blockers name why.

inline constexpr std::size_t kMaxNeuralBlocks = 512;
// Every .comp in the set declares local_size 8x8x1; the tile
// grid below is at input-tile resolution. Per-stage thread
// remapping (channels, upsample output grid) is part of what
// descriptor qualification must evidence, not assumed here.
inline constexpr std::uint32_t kNeuralLocalSize = 8;

enum class NeuralDispatchBlocker : std::uint32_t {
    none = 0,
    // No weights loaded at all (absent file / zero bytes).
    weights_absent = 1u << 0,
    // Weights exist but no qualified garlic residency for them.
    weights_not_resident = 1u << 1,
    // No qualified GPU descriptor set for input/intermediate/
    // output tiles (incl. any display-buffer target).
    descriptor_unqualified = 1u << 2,
    // Hook reentrancy / flip ordering / queue-full unproven
    // (subset of the submit gate, named separately).
    hook_submit_unproven = 1u << 3,
    // GPU probe has not proven arena + submit + fence.
    probe_unproven = 1u << 4,
    // Embedded registry incomplete (count != expected or no code).
    shaders_incomplete = 1u << 5,
    // A shader needs scratch, which stays unqualified.
    scratch_blocked = 1u << 6,
    // Garlic arena plan failed (incl. over the 64 MiB cap).
    arena_unqualified = 1u << 7,
    // Frame dispatch stream exceeds the cmdbuf capacity.
    cmdbuf_too_small = 1u << 8,
    // Any submit-gate blocker (detail in submit_blockers).
    submit_gate_blocked = 1u << 9,
    // A listed block's kernel is semantically incomplete
    // (block_upsample template/no-op, stage_sequence.h).
    // Derived from the registry + request.blocks, never from
    // caller evidence: 20 embedded, hash-verified .sb do not
    // clear it.
    shader_semantics_incomplete = 1u << 10,
    // No coherent registered-frame pixels (frame_capture_evidence).
    pixels_unproven = 1u << 11,
    // Packed export not revalidated as audited export.
    export_unverified = 1u << 12,
};

// Gate evidence, all defaulting to the safe value. The two
// verdicts must come from evaluate_submit_gate /
// evaluate_gpu_probe; a default-constructed verdict still
// fails closed (may_submit false, nothing proven).
struct NeuralDispatchEvidence {
    bool weights_present = false;
    std::uint64_t weights_bytes = 0;
    bool weights_resident_qualified = false;
    bool descriptor_qualified = false;
    std::uint32_t embedded_shader_count = 0;
    std::uint64_t shader_code_bytes = 0;  // summed .sb code
    bool scratch_clear = false;
    bool pixels_coherent = false;
    bool audited_export_verified = false;
    SubmitGateVerdict submit_gate{};
    GpuProbeVerdict probe{};
};

struct NeuralDispatchRequest {
    std::uint32_t frame_width = 0;
    std::uint32_t frame_height = 0;
    // 64x64 is the documented default tile (ADAPTIVE_SR doc);
    // a tuning knob, not ABI.
    std::uint32_t tile_width = 64;
    std::uint32_t tile_height = 64;
    // Scheduler decisions, grid_w * grid_h entries, row-major.
    const SrTileDecision* decisions = nullptr;
    std::size_t decision_count = 0;
    // Block kinds in model-graph order (caller/manifest owned).
    const StageBlock* blocks = nullptr;
    std::size_t block_count = 0;
    // Intermediate channel count for binding-11/12 sizing
    // (sequences with a fixed channels_per_plane ignore it).
    // Zero with neural work present fails closed: the arena
    // cannot be sized on a guess.
    std::uint32_t channels = 0;
    std::uint32_t cmdbuf_capacity_dwords = 0;
    // One indirect resource table per embedded shader, reused
    // across tiles (the bridge's current 4096 choice).
    std::uint64_t table_bytes_per_shader = 4096;
    NeuralDispatchEvidence evidence{};
};

struct NeuralTileDispatch {
    std::uint32_t tile_index = 0;
    std::uint32_t tile_x = 0;
    std::uint32_t tile_y = 0;
    std::uint32_t pixel_x = 0;
    std::uint32_t pixel_y = 0;
    std::uint32_t width = 0;   // edge tiles are clipped
    std::uint32_t height = 0;
    SrScale scale = SrScale::fallback;
    bool from_cache = false;
    // 0 fallback/cache, 1 for x2/x4, 2 for chained x8/x16.
    std::uint32_t passes = 0;
    // ceil(width/8) x ceil(height/8) at input resolution.
    std::uint32_t input_groups_x = 0;
    std::uint32_t input_groups_y = 0;
    std::uint32_t dispatch_count = 0;  // passes * stages/pass
};

struct NeuralDispatchPlan {
    // True only with neural work present and zero blockers.
    bool ready = false;
    // All cache/fallback: submit nothing, flip plain. This is
    // not an error and adds no arena/cmdbuf blockers.
    bool skip_neural_pass = true;
    std::uint32_t blockers = 0;         // NeuralDispatchBlocker
    std::uint32_t submit_blockers = 0;  // SubmitBlocker detail
    std::uint32_t probe_blockers = 0;   // GpuProbeBlocker detail
    std::uint32_t grid_w = 0;
    std::uint32_t grid_h = 0;
    std::uint32_t tile_count = 0;
    std::uint32_t neural_tiles = 0;
    std::uint32_t cached_tiles = 0;
    std::uint32_t fallback_tiles = 0;
    std::uint32_t stages_per_pass = 0;
    std::uint32_t total_passes = 0;  // summed over tiles
    std::uint64_t dispatch_count = 0;
    // EOP+WaitMem pairs between consecutive dispatches; the
    // final CPU-polled EOP is submission's, counted in its
    // dword budget, not here.
    std::uint64_t inter_dispatch_fences = 0;
    SubmissionPlan submission{};
    bool submission_valid = false;
    DeviceArenaLayout arena{};
    bool arena_valid = false;
    // Arena request breakdown (staging slot carries the
    // binding-11/12 intermediates; see header comment).
    std::uint64_t cmdbuf_bytes = 0;
    std::uint64_t code_bytes = 0;
    std::uint64_t table_bytes = 0;
    std::uint64_t intermediate_bytes = 0;
    std::uint64_t weights_bytes = 0;  // outside the arena
};

enum class NeuralDispatchError {
    none,
    null_input,
    null_output,
    output_too_small,  // plan summary still filled
    bad_geometry,
    too_many_tiles,
    decision_count_mismatch,
    bad_blocks,
    bad_channels,
    overflow,
};

// One-of-each-kind template blocks (see header comment).
const StageBlock* neural_template_blocks(std::size_t* count) noexcept;
inline constexpr std::uint32_t kNeuralTemplateStages = 14;

// Build the per-tile dispatch plan + frame budget, fail-closed.
// tile_output capacity must cover grid_w * grid_h entries.
NeuralDispatchError build_neural_dispatch_plan(
    const NeuralDispatchRequest& request,
    NeuralTileDispatch* tile_output, std::size_t tile_capacity,
    NeuralDispatchPlan* plan_out) noexcept;

// Name of a single blocker bit, for logging; "none"/"unknown".
const char* neural_dispatch_blocker_string(
    std::uint32_t single_bit) noexcept;
const char* neural_dispatch_error_string(
    NeuralDispatchError error) noexcept;

}  // namespace pne::gcn8

#endif
