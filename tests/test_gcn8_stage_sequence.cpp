// Host contract test for the 13 stage kernels sequencing
// (platform/ps4/gcn8/host/stage_sequence.*, docs/GCN8_SHADER_STAGES.md).
#include "stage_sequence.h"

#include <cassert>
#include <cstring>
#include <iostream>

using namespace pne::gcn8;

static void test_all_sequences_valid() {
    assert(validate_all_stage_sequences());
    std::size_t count = 0;
    const StageInfo* stages = all_stage_infos(&count);
    assert(stages != nullptr);
    assert(count == kStageKernelCount);
    for (std::size_t i = 0; i < count; ++i) {
        assert(stages[i].gcn_code_bytes > 0);
        assert(stages[i].gcn_code_bytes <= 1016);  // .sb chunk cap
        assert(find_stage_info(stages[i].shader_name) == &stages[i]);
    }
    assert(find_stage_info("block_upsample") != nullptr);
    // Semantic gate: block_upsample is a template/no-op, so
    // any list naming it (or the whole registry) is incomplete
    // even though its .sb is embedded and valid.
    assert(!find_stage_info("block_upsample")->semantics_complete);
    assert(find_stage_info("block_upsample")->gcn_code_bytes == 24);
    for (std::size_t i = 0; i < count; ++i)
        assert(stages[i].semantics_complete);
    const StageBlock with_upsample[] = {StageBlock::input,
                                        StageBlock::upsample,
                                        StageBlock::final};
    assert(!stage_semantics_complete(with_upsample, 3));
    assert(std::strcmp(first_incomplete_stage(with_upsample, 3),
                       "block_upsample") == 0);
    const StageBlock without_upsample[] = {StageBlock::input,
                                           StageBlock::final};
    assert(stage_semantics_complete(without_upsample, 2));
    assert(first_incomplete_stage(without_upsample, 2) == nullptr);
    assert(!stage_semantics_complete(nullptr, 0));
    assert(!stage_semantics_complete(without_upsample, 0));
    assert(!all_registered_stage_semantics_complete());
    assert(find_stage_info("block_vit") == nullptr);  // monolith gone
    assert(find_stage_info(nullptr) == nullptr);
}

static void test_final_bindings_and_planes() {
    assert(stage_sequence_for(StageBlock::input)->final_output_binding == 11);
    assert(stage_sequence_for(StageBlock::fused)->final_output_binding == 12);
    assert(stage_sequence_for(StageBlock::split_512)->final_output_binding == 12);
    assert(stage_sequence_for(StageBlock::vit)->final_output_binding == 12);
    assert(stage_sequence_for(StageBlock::final)->final_output_binding == 11);
    assert(stage_sequence_for(StageBlock::vit)->binding12_planes == 3);
    assert(stage_sequence_for(StageBlock::split_512)->binding12_planes == 2);
    assert(stage_sequence_for(StageBlock::vit)->binding11_planes == 1);
    assert(stage_sequence_by_name("block_final") ==
           stage_sequence_for(StageBlock::final));
    assert(stage_sequence_by_name("nope") == nullptr);
    assert(stage_sequence_by_name(nullptr) == nullptr);
}

static void test_buffer_bytes() {
    // vit binding 12: 3 planes * spatial * channels floats.
    const StageSequence* vit = stage_sequence_for(StageBlock::vit);
    assert(intermediate_buffer_bytes(vit, 12, 100, 1024) ==
           3u * 100u * 1024u * sizeof(float));
    assert(intermediate_buffer_bytes(vit, 11, 100, 1024) ==
           100u * 1024u * sizeof(float));
    // split_512 binding 12: 2 planes.
    const StageSequence* split = stage_sequence_for(StageBlock::split_512);
    assert(intermediate_buffer_bytes(split, 12, 64, 512) ==
           2u * 64u * 512u * sizeof(float));
    // fused plane is fixed at 4 channels regardless of block channels.
    const StageSequence* fused = stage_sequence_for(StageBlock::fused);
    assert(intermediate_buffer_bytes(fused, 12, 100, 999) ==
           100u * 4u * sizeof(float));
    // Errors fail closed.
    assert(intermediate_buffer_bytes(vit, 12, 0, 1024) == 0);
    assert(intermediate_buffer_bytes(vit, 13, 100, 1024) == 0);
    assert(intermediate_buffer_bytes(vit, 12, 0xFFFFFFFFu, 0xFFFFFFFFu) == 0);
    assert(intermediate_buffer_bytes(nullptr, 12, 100, 1024) == 0);
}

static void test_plan_barriers() {
    const StageBlock blocks[] = {StageBlock::input, StageBlock::vit,
                                 StageBlock::final};
    PlanStep steps[32];
    std::size_t needed = 0;
    assert(build_stage_plan(blocks, 3, steps, 32, &needed) ==
           StagePlanError::none);
    // dispatches 2+3+2=7, barriers between consecutive = 6
    assert(needed == 13);
    std::size_t dispatches = 0;
    for (std::size_t i = 0; i < needed; ++i) {
        if (i % 2 == 0) {
            assert(steps[i].kind == PlanStepKind::dispatch);
            assert(steps[i].stage != nullptr);
            ++dispatches;
        } else {
            assert(steps[i].kind == PlanStepKind::barrier);
        }
    }
    assert(dispatches == 7);
    assert(std::strcmp(steps[0].stage->shader_name, "block_input_s1") == 0);
    assert(std::strcmp(steps[12].stage->shader_name, "block_final_s2") == 0);
    // Too-small output reports the needed size and fails closed.
    std::size_t needed2 = 0;
    assert(build_stage_plan(blocks, 3, steps, 4, &needed2) ==
           StagePlanError::output_too_small);
    assert(needed2 == needed);
    // Null output with zero blocks is a valid empty plan.
    assert(build_stage_plan(nullptr, 0, nullptr, 0, &needed) ==
           StagePlanError::none);
    assert(needed == 0);
    assert(build_stage_plan(nullptr, 1, steps, 32, &needed) ==
           StagePlanError::null_blocks);
}

static void test_sr_stage_work() {
    SrTileDecision predicted[3] = {};
    predicted[0] = {SrScale::x4, false};
    predicted[1] = {SrScale::fallback, false};
    predicted[2] = {SrScale::x16, true};  // cached: free, no pass
    SrTileDecision reconciled[3] = {};
    reconciled[0] = {SrScale::x16, false};  // chained: 2 passes
    reconciled[1] = {SrScale::fallback, false};
    reconciled[2] = {SrScale::x2, true};
    SrStageWork work = sr_stage_work(predicted, reconciled, 3);
    assert(work.precompute_passes == 1);
    assert(work.correction_passes == 2);
    assert(work.enhanced_tiles == 1);
    assert(work.cached_tiles == 1);
    assert(work.fallback_tiles == 1);
    assert(!work.skip_neural_pass);

    // All cache/fallback: no dispatch, plain flip.
    SrTileDecision idle[2] = {{SrScale::fallback, false},
                              {SrScale::x4, true}};
    SrStageWork none = sr_stage_work(idle, idle, 2);
    assert(none.skip_neural_pass);
    assert(none.precompute_passes == 0 && none.correction_passes == 0);

    // No prediction available: correction only.
    SrStageWork nopred = sr_stage_work(nullptr, reconciled, 3);
    assert(nopred.precompute_passes == 0);
    assert(nopred.correction_passes == 2);
}

int main() {
    test_all_sequences_valid();
    test_final_bindings_and_planes();
    test_buffer_bytes();
    test_plan_barriers();
    test_sr_stage_work();
    std::cout << "all tests passed\n";
    return 0;
}
