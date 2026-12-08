#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "gnm_submit_gate.h"
#include "shader_binaries.h"

using namespace pne::gcn8;

int main() {
    // The embedded 19-shader set needs no scratch programming:
    // every .sb parses with scratch_bytes == 0 and SCRATCH_EN == 0.
    std::size_t count = 0;
    const ShaderBinary* const* binaries = get_shader_binaries(&count);
    assert(binaries && count == 19);
    std::vector<SbCsRegisters> regs(count);
    for (std::size_t i = 0; i < count; ++i) {
        assert(parse_sb_cs_registers(binaries[i]->data, binaries[i]->size,
                                     &regs[i]) == GnmCsError::none);
        assert(regs[i].scratch_bytes == 0);
        assert((regs[i].rsrc2 & 1u) == 0);
        assert(binaries[i]->scratch_bytes_per_thread == 0);
    }
    ScratchAssessment assessment{};
    assert(assess_scratch(regs.data(), count, &assessment) ==
           ScratchError::none);
    assert(!assessment.any_scratch && !assessment.dispatch_blocked);
    assert(assessment.bytes_per_wave == 0);

    // A future scratch-using shader is sized but stays blocked.
    SbCsRegisters scratchy{};
    scratchy.rsrc2 = 1;            // SCRATCH_EN
    scratchy.scratch_bytes = 16;   // per thread
    assert(assess_scratch(&scratchy, 1, &assessment) ==
           ScratchError::none);
    assert(assessment.any_scratch && assessment.dispatch_blocked);
    // 16*64 = 1024, aligned, odd-item bit already set.
    assert(assessment.bytes_per_wave == 1024);
    assert(assessment.tmpring_wavesize_field == 1);
    scratchy.scratch_bytes = 48;   // 48*64 = 3072 -> |1024 = 4096? no:
    assert(assess_scratch(&scratchy, 1, &assessment) ==
           ScratchError::none);
    assert(assessment.bytes_per_wave == (3072u | 1024u));

    // Inconsistent / degenerate inputs fail closed.
    scratchy.rsrc2 = 0;  // sized but SCRATCH_EN clear
    assert(assess_scratch(&scratchy, 1, &assessment) ==
           ScratchError::inconsistent_shader);
    scratchy.rsrc2 = 1;
    scratchy.scratch_bytes = 0;
    assert(assess_scratch(&scratchy, 1, &assessment) ==
           ScratchError::inconsistent_shader);
    assert(assess_scratch(nullptr, 1, &assessment) ==
           ScratchError::null_input);
    assert(assess_scratch(regs.data(), 0, &assessment) ==
           ScratchError::empty_set);
    scratchy.scratch_bytes = 0x40000;  // WAVESIZE field overflow
    assert(assess_scratch(&scratchy, 1, &assessment) ==
           ScratchError::overflow);

    // Default evidence: observe-only, every blocker named.
    SubmitFlightGuard guard{};
    SubmitGateEvidence evidence{};
    SubmitGateVerdict verdict = evaluate_submit_gate(evidence, guard);
    assert(!verdict.may_submit_own_dcb);
    assert(verdict.blockers != 0);
    assert(verdict.title_buffers_untouched &&
           verdict.flip_args_untouched);

    // Full evidence + free guard: the only may-submit state.
    evidence.preflight_green = true;
    evidence.activation_confirmed = true;
    evidence.scratch_clear = true;
    evidence.arena_qualified = true;
    evidence.fence_qualified = true;
    evidence.submits_allowed = true;
    evidence.hook_reentrancy_proven = true;
    evidence.flip_ordering_proven = true;
    evidence.queue_full_fallback_proven = true;
    verdict = evaluate_submit_gate(evidence, guard);
    assert(verdict.may_submit_own_dcb && verdict.blockers == 0);

    // Single-flight: nested entry plain-flips until release.
    assert(submit_guard_try_acquire(&guard));
    assert(!submit_guard_try_acquire(&guard));
    verdict = evaluate_submit_gate(evidence, guard);
    assert(!verdict.may_submit_own_dcb);
    assert(verdict.blockers &
           static_cast<std::uint32_t>(SubmitBlocker::submit_in_flight));
    submit_guard_release(&guard);
    verdict = evaluate_submit_gate(evidence, guard);
    assert(verdict.may_submit_own_dcb);
    assert(guard.generation == 1);
    return 0;
}
