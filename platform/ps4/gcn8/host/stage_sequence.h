#ifndef PNE_GCN8_STAGE_SEQUENCE_H
#define PNE_GCN8_STAGE_SEQUENCE_H

#include <cstddef>
#include <cstdint>

#include "adaptive_sr_scheduler.h"

namespace pne::gcn8 {

// Host-side contract for sequencing the redesigned block shaders
// (docs/GCN8_SHADER_STAGES.md). The five monolithic blocks became 13
// stage kernels that ping-pong the intermediate buffers (binding 11
// <-> 12); descriptors never move, and the host must issue a barrier
// between stage dispatches because each stage consumes the previous
// stage's writes. This header is the single source of truth for the
// order, the read/write bindings, the intermediate plane counts and
// the final output binding of every block. It does not create GPU
// pipelines or descriptors; the PS4 runtime consumes the dispatch
// plan built here and maps each step to its GNM backend.

enum class StageBlock : std::uint8_t {
    input,     // block_input:    s1 -> s2, final in binding 11
    fused,     // block_fused:    s1 -> s2 -> s3, final in binding 12
    split_512, // block_split_512: s1 -> s2 -> s3, final in binding 12
               // plane 0; binding 12 needs 2 planes
    vit,       // block_vit:      s1 -> s2 -> s3, final in binding 12;
               // binding 12 needs 3 planes during s1 -> s2
    upsample,  // block_upsample: single kernel, final in binding 12
    final,     // block_final:    s1 -> s2, final in binding 11
               // (changed from the monolithic binding 12)
};

struct StageInfo {
    const char* shader_name;   // .comp / .sb base name
    StageBlock block;
    std::uint8_t stage_index;  // 0-based within the block sequence
    std::uint8_t stage_count;  // stages in this block's sequence
    // Intermediate bindings touched by this stage. read_binding is
    // the ping-pong source (11 or 12), or 0 when the stage reads the
    // input image instead (block_input_s1). write_binding is 11 or 12.
    std::uint8_t read_binding;
    std::uint8_t write_binding;
    // Measured GCN code size from the PSBC -n build that passed
    // tools/validate_psbc_sb.py (docs/GCN8_SHADER_STAGES.md).
    std::uint32_t gcn_code_bytes;
    // Semantic completeness, audited against the .comp source
    // (2026-12-09): false means the kernel is a template/no-op
    // that does not write its output, however valid its .sb
    // container is. block_upsample is the one false entry
    // (24 B of GCN, no output store); every gate that could
    // dispatch it must stay closed until it is implemented.
    bool semantics_complete;
};

struct StageSequence {
    StageBlock block;
    const char* block_name;  // original monolithic block name
    const StageInfo* stages;
    std::uint8_t stage_count;
    // Binding holding the block's final output after the last stage.
    std::uint8_t final_output_binding;
    // Planes the binding-11 / binding-12 intermediate buffers must
    // hold for this block (one plane = spatial_size * channels
    // floats, except fused whose plane is spatial_size * 4).
    std::uint8_t binding11_planes;
    std::uint8_t binding12_planes;
    // Channels per plane; 0 means "the block's channel count".
    std::uint32_t channels_per_plane;
};

// All 13 stage kernels, in block order.
const StageInfo* all_stage_infos(std::size_t* count) noexcept;
inline constexpr std::size_t kStageKernelCount = 13;

// Sequence for a block kind; never null for a valid StageBlock.
const StageSequence* stage_sequence_for(StageBlock block) noexcept;
// Sequence by original block name ("block_vit", ...); null if unknown
// (including the removed monolithic stage names like "block_vit_s1"
// passed as a block name is still rejected: use find_stage_info).
const StageSequence* stage_sequence_by_name(const char* block_name) noexcept;
const StageInfo* find_stage_info(const char* shader_name) noexcept;

// Structural validation: stages are ordered, ping-pong bindings chain
// (each stage reads what the previous wrote, except a first stage
// reading binding 0/11), no stage reads and writes the same
// intermediate, final binding matches the last write, plane counts
// cover the sequence. Fail-closed: false on any inconsistency.
bool validate_stage_sequence(const StageSequence* sequence) noexcept;
bool validate_all_stage_sequences() noexcept;

// Semantic gate: true only when every stage of every listed
// block is semantics_complete. Fail-closed on null/empty list
// or unknown block. first_incomplete_stage names the first
// offending kernel ("block_upsample" today) or returns null.
// all_registered_stage_semantics_complete covers every block
// in the registry, for callers that cannot name a block list.
bool stage_semantics_complete(const StageBlock* blocks,
                              std::size_t block_count) noexcept;
const char* first_incomplete_stage(const StageBlock* blocks,
                                   std::size_t block_count) noexcept;
bool all_registered_stage_semantics_complete() noexcept;

// Bytes one intermediate buffer must hold: planes * spatial_size *
// channels * sizeof(float), with overflow and zero checks.
// channels is the block channel count (ignored when the sequence
// fixes channels_per_plane, e.g. fused = 4). Returns 0 on error.
std::size_t intermediate_buffer_bytes(const StageSequence* sequence,
                                      std::uint32_t binding,
                                      std::uint32_t spatial_size,
                                      std::uint32_t channels) noexcept;

// One step of a dispatch plan. A barrier step must be issued between
// consecutive dispatches (stage -> stage and block -> block): the
// consumer reads the producer's intermediate writes.
enum class PlanStepKind : std::uint8_t { dispatch, barrier };
struct PlanStep {
    PlanStepKind kind = PlanStepKind::barrier;
    const StageInfo* stage = nullptr;  // set for dispatch steps
    StageBlock block = StageBlock::input;
};

enum class StagePlanError {
    none,
    null_blocks,
    null_output,
    output_too_small,
    unknown_block,
};

// Build the ordered dispatch/barrier plan for a list of blocks
// (e.g. one neural pass). Barriers are inserted between every pair
// of consecutive dispatches and never at the ends. On
// output_too_small, *step_count_out still receives the needed size.
StagePlanError build_stage_plan(const StageBlock* blocks,
                                std::size_t block_count,
                                PlanStep* output,
                                std::size_t output_capacity,
                                std::size_t* step_count_out) noexcept;

// --- Adaptive SR integration ---------------------------------------
// The prediction/scheduler contract (adaptive_sr_*.h) decides which
// tiles get neural enhancement and at which scale; this maps those
// decisions onto stage-sequence work without inventing a backend:
// a chained scale (x8/x16) needs two neural passes over the block
// sequence, x2/x4 one pass, cache hits and fallback tiles none.
// Precompute work comes from the predicted frame's decisions (run
// ahead, before the flip deadline); correction work from the
// reconciled decisions for tiles the prediction missed.
struct SrStageWork {
    std::uint32_t precompute_passes = 0;  // passes from prediction
    std::uint32_t correction_passes = 0;  // passes after reconcile
    std::uint32_t enhanced_tiles = 0;     // non-cache, non-fallback
    std::uint32_t cached_tiles = 0;
    std::uint32_t fallback_tiles = 0;
    // True when no dispatch is needed at all (all cache/fallback):
    // the runtime must skip the neural pass and flip plain.
    bool skip_neural_pass = true;
};

// predicted may be null (no prediction: precompute_passes = 0).
// reconciled is the post-reconcile decision set for the actual frame.
SrStageWork sr_stage_work(const SrTileDecision* predicted,
                          const SrTileDecision* reconciled,
                          std::size_t tile_count) noexcept;

}  // namespace pne::gcn8

#endif
