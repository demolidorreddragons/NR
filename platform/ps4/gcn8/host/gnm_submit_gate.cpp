#include "gnm_submit_gate.h"

namespace pne::gcn8 {
namespace {

// Pre-GFX11 WAVESIZE granularity; the field is bytes >> 10 and
// the odd-item interleave bit is the granularity bit itself.
constexpr std::uint64_t kScratchGranularityBytes = 1024;
constexpr std::uint32_t kScratchFieldShift = 10;
constexpr std::uint64_t kScratchFieldMax = 0x1fff;

}  // namespace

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
        std::uint64_t per_wave =
            (raw + kScratchGranularityBytes - 1) &
            ~(kScratchGranularityBytes - 1);
        per_wave |= kScratchGranularityBytes;  // Mesa interleave bit
        if ((per_wave >> kScratchFieldShift) > kScratchFieldMax)
            return ScratchError::overflow;
        result.bytes_per_wave = static_cast<std::uint32_t>(per_wave);
        result.tmpring_wavesize_field =
            static_cast<std::uint32_t>(per_wave >> kScratchFieldShift);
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
    auto add_blocker = [&blockers](bool proven, SubmitBlocker blocker) {
        if (!proven) blockers |= static_cast<std::uint32_t>(blocker);
    };
    add_blocker(e.preflight_green, SubmitBlocker::preflight_not_green);
    add_blocker(e.activation_confirmed,
                SubmitBlocker::activation_unconfirmed);
    add_blocker(e.scratch_clear, SubmitBlocker::scratch_blocked);
    add_blocker(e.arena_qualified, SubmitBlocker::arena_unqualified);
    add_blocker(e.fence_qualified, SubmitBlocker::fence_unqualified);
    add_blocker(e.submits_allowed, SubmitBlocker::submits_not_allowed);
    add_blocker(e.hook_reentrancy_proven,
                SubmitBlocker::hook_reentrancy_unproven);
    add_blocker(e.flip_ordering_proven,
                SubmitBlocker::flip_ordering_unproven);
    add_blocker(e.queue_full_fallback_proven,
                SubmitBlocker::queue_full_fallback_unproven);
    add_blocker(!guard.in_flight, SubmitBlocker::submit_in_flight);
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
