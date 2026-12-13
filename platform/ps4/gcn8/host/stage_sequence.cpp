#include "stage_sequence.h"

#include <cstring>
#include <limits>

namespace pne::gcn8 {
namespace {

// Measured GCN code sizes: docs/GCN8_SHADER_STAGES.md (PSBC -n,
// validate_psbc_sb.py PASS). Bindings per stage file headers.
const StageInfo kStages[] = {
    // block_input: s1 reads input image [0] -> [12]; s2 [12] -> [11].
    {"block_input_s1", StageBlock::input, 0, 2, 0, 12, 628, true},
    {"block_input_s2", StageBlock::input, 1, 2, 12, 11, 368, true},
    // block_fused: [11] -> [12] -> [11] -> [12].
    {"block_fused_s1", StageBlock::fused, 0, 3, 11, 12, 600, true},
    {"block_fused_s2", StageBlock::fused, 1, 3, 12, 11, 1004, true},
    {"block_fused_s3", StageBlock::fused, 2, 3, 11, 12, 748, true},
    // block_split_512: [11] -> [12] (2 planes) -> [11] -> [12] plane 0.
    {"block_split_512_s1", StageBlock::split_512, 0, 3, 11, 12, 980, true},
    {"block_split_512_s2", StageBlock::split_512, 1, 3, 12, 11, 488, true},
    {"block_split_512_s3", StageBlock::split_512, 2, 3, 11, 12, 876, true},
    // block_vit: [11] -> [12] (3 planes) -> [11] -> [12].
    {"block_vit_s1", StageBlock::vit, 0, 3, 11, 12, 984, true},
    {"block_vit_s2", StageBlock::vit, 1, 3, 12, 11, 684, true},
    {"block_vit_s3", StageBlock::vit, 2, 3, 11, 12, 856, true},
    // block_final: [11] -> [12] -> [11] (final moved 12 -> 11).
    {"block_final_s1", StageBlock::final, 0, 2, 11, 12, 584, true},
    {"block_final_s2", StageBlock::final, 1, 2, 12, 11, 264, true},
};

// Template/no-op (audit 2026-12-09): 24 B of GCN, writes no
// output. semantics_complete=false keeps every dispatch gate
// closed even with all 20 .sb embedded and hash-verified.
const StageInfo kUpsample = {"block_upsample", StageBlock::upsample,
                             0, 1, 11, 12, 24, false};

const StageSequence kSequences[] = {
    {StageBlock::input, "block_input", &kStages[0], 2, 11, 1, 1, 32},
    {StageBlock::fused, "block_fused", &kStages[2], 3, 12, 1, 1, 4},
    {StageBlock::split_512, "block_split_512", &kStages[5], 3, 12, 1, 2, 0},
    {StageBlock::vit, "block_vit", &kStages[8], 3, 12, 1, 3, 0},
    {StageBlock::upsample, "block_upsample", &kUpsample, 1, 12, 1, 1, 0},
    {StageBlock::final, "block_final", &kStages[11], 2, 11, 1, 1, 32},
};

std::uint32_t passes_for(const SrTileDecision* decisions,
                         std::size_t tile_count) noexcept {
    std::uint32_t passes = 0;
    if (!decisions) return 0;
    for (std::size_t i = 0; i < tile_count; ++i) {
        if (decisions[i].from_cache) continue;
        std::uint32_t needed = 0;
        switch (decisions[i].scale) {
            case SrScale::fallback: needed = 0; break;
            case SrScale::x1:
            case SrScale::x2:
            case SrScale::x4: needed = 1; break;
            case SrScale::x8:
            case SrScale::x16: needed = 2; break;  // chained models
        }
        if (needed > passes) passes = needed;
    }
    return passes;
}

}  // namespace

const StageInfo* all_stage_infos(std::size_t* count) noexcept {
    if (count) *count = kStageKernelCount;
    return kStages;
}

const StageSequence* stage_sequence_for(StageBlock block) noexcept {
    for (const StageSequence& seq : kSequences) {
        if (seq.block == block) return &seq;
    }
    return nullptr;
}

const StageSequence* stage_sequence_by_name(const char* block_name) noexcept {
    if (!block_name) return nullptr;
    for (const StageSequence& seq : kSequences) {
        if (std::strcmp(seq.block_name, block_name) == 0) return &seq;
    }
    return nullptr;
}

const StageInfo* find_stage_info(const char* shader_name) noexcept {
    if (!shader_name) return nullptr;
    for (const StageInfo& stage : kStages) {
        if (std::strcmp(stage.shader_name, shader_name) == 0) return &stage;
    }
    if (std::strcmp(kUpsample.shader_name, shader_name) == 0) return &kUpsample;
    return nullptr;
}

bool validate_stage_sequence(const StageSequence* sequence) noexcept {
    if (!sequence || !sequence->stages || sequence->stage_count == 0) {
        return false;
    }
    if (sequence->binding11_planes == 0 || sequence->binding12_planes == 0) {
        return false;
    }
    for (std::uint8_t i = 0; i < sequence->stage_count; ++i) {
        const StageInfo& stage = sequence->stages[i];
        if (stage.block != sequence->block) return false;
        if (stage.stage_index != i) return false;
        if (stage.stage_count != sequence->stage_count) return false;
        if (stage.write_binding != 11 && stage.write_binding != 12) return false;
        if (stage.read_binding == stage.write_binding) return false;
        if (i == 0) {
            // First stage reads the input image or the incoming
            // intermediate; never the buffer it is about to write.
            if (stage.read_binding != 0 && stage.read_binding != 11 &&
                stage.read_binding != 12) {
                return false;
            }
        } else {
            // Ping-pong chain: read exactly what the previous wrote.
            if (stage.read_binding != sequence->stages[i - 1].write_binding) {
                return false;
            }
        }
    }
    const StageInfo& last = sequence->stages[sequence->stage_count - 1];
    return sequence->final_output_binding == last.write_binding;
}

const char* first_incomplete_stage(const StageBlock* blocks,
                                   std::size_t block_count) noexcept {
    if (!blocks) return nullptr;
    for (std::size_t i = 0; i < block_count; ++i) {
        const StageSequence* seq = stage_sequence_for(blocks[i]);
        if (!seq) continue;  // unknown: completeness check fails
        for (std::uint8_t s = 0; s < seq->stage_count; ++s) {
            if (!seq->stages[s].semantics_complete)
                return seq->stages[s].shader_name;
        }
    }
    return nullptr;
}

bool stage_semantics_complete(const StageBlock* blocks,
                              std::size_t block_count) noexcept {
    if (!blocks || block_count == 0) return false;
    for (std::size_t i = 0; i < block_count; ++i) {
        if (!stage_sequence_for(blocks[i])) return false;
    }
    return first_incomplete_stage(blocks, block_count) == nullptr;
}

bool all_registered_stage_semantics_complete() noexcept {
    for (const StageSequence& seq : kSequences) {
        if (!stage_semantics_complete(&seq.block, 1)) return false;
    }
    return true;
}

bool validate_all_stage_sequences() noexcept {
    std::size_t total_stages = 0;
    for (const StageSequence& seq : kSequences) {
        if (!validate_stage_sequence(&seq)) return false;
        if (seq.block != StageBlock::upsample) total_stages += seq.stage_count;
    }
    return total_stages == kStageKernelCount;
}

std::size_t intermediate_buffer_bytes(const StageSequence* sequence,
                                      std::uint32_t binding,
                                      std::uint32_t spatial_size,
                                      std::uint32_t channels) noexcept {
    if (!sequence || spatial_size == 0) return 0;
    std::uint32_t planes = 0;
    if (binding == 11) planes = sequence->binding11_planes;
    if (binding == 12) planes = sequence->binding12_planes;
    if (planes == 0) return 0;
    const std::uint32_t per_plane_channels =
        sequence->channels_per_plane != 0 ? sequence->channels_per_plane
                                          : channels;
    if (per_plane_channels == 0) return 0;
    const std::size_t max = std::numeric_limits<std::size_t>::max();
    std::size_t floats = planes;
    if (floats > max / spatial_size) return 0;
    floats *= spatial_size;
    if (floats > max / per_plane_channels) return 0;
    floats *= per_plane_channels;
    if (floats > max / sizeof(float)) return 0;
    return floats * sizeof(float);
}

StagePlanError build_stage_plan(const StageBlock* blocks,
                                std::size_t block_count,
                                PlanStep* output,
                                std::size_t output_capacity,
                                std::size_t* step_count_out) noexcept {
    if (block_count > 0 && !blocks) return StagePlanError::null_blocks;
    std::size_t dispatches = 0;
    for (std::size_t i = 0; i < block_count; ++i) {
        const StageSequence* seq = stage_sequence_for(blocks[i]);
        if (!seq) return StagePlanError::unknown_block;
        dispatches += seq->stage_count;
    }
    const std::size_t needed =
        dispatches == 0 ? 0 : dispatches + (dispatches - 1);  // barriers
    if (step_count_out) *step_count_out = needed;
    if (needed == 0) return StagePlanError::none;
    if (!output) return StagePlanError::null_output;
    if (output_capacity < needed) return StagePlanError::output_too_small;

    std::size_t at = 0;
    bool first = true;
    for (std::size_t i = 0; i < block_count; ++i) {
        const StageSequence* seq = stage_sequence_for(blocks[i]);
        for (std::uint8_t s = 0; s < seq->stage_count; ++s) {
            if (!first) {
                output[at++] = {PlanStepKind::barrier, nullptr, blocks[i]};
            }
            first = false;
            output[at++] = {PlanStepKind::dispatch, &seq->stages[s], blocks[i]};
        }
    }
    return StagePlanError::none;
}

SrStageWork sr_stage_work(const SrTileDecision* predicted,
                          const SrTileDecision* reconciled,
                          std::size_t tile_count) noexcept {
    SrStageWork work;
    work.precompute_passes = passes_for(predicted, tile_count);
    work.correction_passes = passes_for(reconciled, tile_count);
    if (reconciled) {
        for (std::size_t i = 0; i < tile_count; ++i) {
            if (reconciled[i].from_cache) {
                ++work.cached_tiles;
            } else if (reconciled[i].scale == SrScale::fallback) {
                ++work.fallback_tiles;
            } else {
                ++work.enhanced_tiles;
            }
        }
    }
    work.skip_neural_pass =
        work.precompute_passes == 0 && work.correction_passes == 0;
    return work;
}

}  // namespace pne::gcn8
