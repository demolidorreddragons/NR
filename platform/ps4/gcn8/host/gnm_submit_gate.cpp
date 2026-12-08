#include "gnm_submit_gate.h"

namespace pne::gcn8 {

ScratchError assess_scratch(const SbCsRegisters* regs, std::size_t count,
                            ScratchAssessment* out) noexcept {
    if (!regs || !out) return ScratchError::null_input;
    if (!count) return ScratchError::empty_set;
    ScratchAssessment result{};
    for (std::size_t i = 0; i < count; ++i) {
        const bool enabled = (regs[i].rsrc2 & 1u) != 0;  // SCRATCH_EN
        const bool sized = regs[i].scratch_bytes != 0;
        if (enabled != sized) return ScratchError::inconsistent_shader;
        if (sized) {
            result.any_scratch = true;
            if (regs[i].scratch_bytes >
                result.max_scratch_bytes_per_thread)
                result.max_scratch_bytes_per_thread =
                    regs[i].scratch_bytes;
        }
    }
    if (result.any_scratch) {
        const std::uint64_t raw =
            static_cast<std::uint64_t>(
                result.max_scratch_bytes_per_thread) *
            kScratchWaveThreads;
        std::uint64_t per_wave = (raw + 1023) & ~std::uint64_t{1023};
        per_wave |= 1024;  // Mesa odd-item interleave bit
        if ((per_wave >> 10) > 0x1fff) return ScratchError::overflow;
        result.bytes_per_wave = static_cast<std::uint32_t>(per_wave);
        result.tmpring_wavesize_field =
            static_cast<std::uint32_t>(per_wave >> 10);
        result.dispatch_blocked = true;
    }
    *out = result;
    return ScratchError::none;
}

bool submit_guard_try_acquire(SubmitFlightGuard* guard) noexcept {
    if (!guard || guard->in_flight) return false;
    guard->in_flight = true;
    ++guard->generation;
    return true;
}

void submit_guard_release(SubmitFlightGuard* guard) noexcept {
    if (guard) guard->in_flight = false;
}

SubmitGateVerdict evaluate_submit_gate(
    const SubmitGateEvidence& e, const SubmitFlightGuard& guard) noexcept {
    SubmitGateVerdict verdict{};
    std::uint32_t blockers = 0;
    if (!e.preflight_green)
        blockers |= static_cast<std::uint32_t>(
            SubmitBlocker::preflight_not_green);
    if (!e.activation_confirmed)
        blockers |= static_cast<std::uint32_t>(
            SubmitBlocker::activation_unconfirmed);
    if (!e.scratch_clear)
        blockers |=
            static_cast<std::uint32_t>(SubmitBlocker::scratch_blocked);
    if (!e.arena_qualified)
        blockers |=
            static_cast<std::uint32_t>(SubmitBlocker::arena_unqualified);
    if (!e.fence_qualified)
        blockers |=
            static_cast<std::uint32_t>(SubmitBlocker::fence_unqualified);
    if (!e.submits_allowed)
        blockers |= static_cast<std::uint32_t>(
            SubmitBlocker::submits_not_allowed);
    if (!e.hook_reentrancy_proven)
        blockers |= static_cast<std::uint32_t>(
            SubmitBlocker::hook_reentrancy_unproven);
    if (!e.flip_ordering_proven)
        blockers |= static_cast<std::uint32_t>(
            SubmitBlocker::flip_ordering_unproven);
    if (!e.queue_full_fallback_proven)
        blockers |= static_cast<std::uint32_t>(
            SubmitBlocker::queue_full_fallback_unproven);
    if (guard.in_flight)
        blockers |=
            static_cast<std::uint32_t>(SubmitBlocker::submit_in_flight);
    verdict.blockers = blockers;
    verdict.may_submit_own_dcb = blockers == 0;
    return verdict;
}

const char* scratch_error_string(ScratchError error) noexcept {
    switch (error) {
        case ScratchError::none: return "none";
        case ScratchError::null_input: return "null_input";
        case ScratchError::empty_set: return "empty_set";
        case ScratchError::inconsistent_shader:
            return "inconsistent_shader";
        case ScratchError::overflow: return "overflow";
    }
    return "unknown";
}

}  // namespace pne::gcn8
