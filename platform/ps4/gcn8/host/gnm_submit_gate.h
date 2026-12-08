#pragma once
#include <cstddef>
#include <cstdint>

#include "gnm_cs_backend.h"

namespace pne::gcn8 {

// Scratch assessment + hook-submission gate (host contract,
// fail-closed; issues nothing itself).
//
// Scratch evidence from the pinned sources:
// - COMPUTE_PGM_RSRC2 bit 0 is SCRATCH_EN (R_00B84C,
//   opengnm/include/pm4/amdgfxregs.h); the .sb CS header carries
//   scratchsizeperthreaddwords (gnm_shaderbinary.h), surfaced as
//   SbCsRegisters::scratch_bytes by gnm_cs_backend.
// - Mesa (opengnm-psbc/src/amd/common/ac_shader_util.c):
//   "Shaders with SCRATCH_EN=0 don't allocate scratch space", and
//   COMPUTE_TMPRING_SIZE (R_00B860, WAVES[11:0]/WAVESIZE[24:12])
//   is only a size descriptor; pre-GFX11 WAVESIZE granularity is
//   1024 bytes (ac_binary.c), and there is no
//   COMPUTE_DISPATCH_SCRATCH_BASE register before GFX11
//   (ac_cmdbuf.h marks it GFX11+). The pinned OpenGNM exposes no
//   scratch-ring allocation/programming API at all.
// - All 19 embedded .sb blobs parse with scratch_bytes == 0 and
//   SCRATCH_EN == 0 (proven by test_gnm_submit_gate against the
//   embedded registry), so the current shader set needs no
//   scratch programming. Any future shader with scratch stays
//   blocked until device evidence qualifies a base path; this
//   gate only sizes the requirement, it never programs it.

inline constexpr std::uint32_t kComputeTmpringSizeReg = 0x00B860u;
inline constexpr std::uint32_t kScratchWaveThreads = 64;  // wave64

enum class ScratchError {
    none,
    null_input,
    empty_set,
    inconsistent_shader,  // SCRATCH_EN and scratch_bytes disagree
    overflow,             // WAVESIZE field cannot hold the size
};

struct ScratchAssessment {
    bool any_scratch = false;
    std::uint32_t max_scratch_bytes_per_thread = 0;
    // Mesa sizing for a scratch-using set: per-wave bytes aligned
    // to the 1024-byte pre-GFX11 granularity, then the odd-item
    // interleave bit (ac_compute_scratch_wavesize). Zero when no
    // shader uses scratch.
    std::uint32_t bytes_per_wave = 0;
    std::uint32_t tmpring_wavesize_field = 0;  // bytes_per_wave>>10
    // True when scratch is used: base programming is unqualified
    // on GFX8 from the pinned sources, so dispatch must not run.
    bool dispatch_blocked = false;
};

ScratchError assess_scratch(const SbCsRegisters* regs, std::size_t count,
                            ScratchAssessment* out) noexcept;

// --- Submitting our own DCB from inside the flip hook ---
//
// Evidenced surface: the plugin hooks
// sceGnmSubmitAndFlipCommandBuffers and runs on the title's
// submit thread before HOOK_CONTINUE (plugin/main.c);
// sceGnmSubmitCommandBuffers + sceGnmSubmitDone are separate
// calls (gnmdriver.h; hardware_smoke.c submits its own DCB that
// way), and sceGnmAreSubmitsAllowed exists as a query. NOT
// evidenced: reentrancy/thread ownership of a nested submit from
// the hook, ordering vs the title's queued flips, and queue-full
// behaviour (ORBIS_GNM_ERROR_SUBMISSION_AND_FLIP_FAILED_QUEUE_FULL
// exists in gnm_error.h). Those stay device-evidence gates below;
// the default (all false) is observe-only plain flip.
//
// Invariant of the only contemplated order: submit our own DCB
// (no flip), SubmitDone, then HOOK_CONTINUE with the title's
// count/address/size arrays and flip arguments untouched. The
// title's buffers are never modified, appended to, or replaced.

enum class SubmitBlocker : std::uint32_t {
    none = 0,
    preflight_not_green = 1u << 0,
    activation_unconfirmed = 1u << 1,
    scratch_blocked = 1u << 2,
    arena_unqualified = 1u << 3,
    fence_unqualified = 1u << 4,
    submits_not_allowed = 1u << 5,     // AreSubmitsAllowed != true
    hook_reentrancy_unproven = 1u << 6,
    flip_ordering_unproven = 1u << 7,
    queue_full_fallback_unproven = 1u << 8,
    submit_in_flight = 1u << 9,        // single-flight guard held
};

struct SubmitGateEvidence {
    bool preflight_green = false;
    bool activation_confirmed = false;
    bool scratch_clear = false;  // from assess_scratch
    bool arena_qualified = false;
    bool fence_qualified = false;
    bool submits_allowed = false;
    bool hook_reentrancy_proven = false;
    bool flip_ordering_proven = false;
    bool queue_full_fallback_proven = false;
};

struct SubmitGateVerdict {
    bool may_submit_own_dcb = false;  // only with zero blockers
    std::uint32_t blockers = 0;       // SubmitBlocker mask
    bool title_buffers_untouched = true;
    bool flip_args_untouched = true;
};

// Single-flight guard: a nested/reentrant hook entry while our
// submit is in flight must plain-flip, never submit twice.
struct SubmitFlightGuard {
    bool in_flight = false;
    std::uint64_t generation = 0;
};

bool submit_guard_try_acquire(SubmitFlightGuard* guard) noexcept;
void submit_guard_release(SubmitFlightGuard* guard) noexcept;

SubmitGateVerdict evaluate_submit_gate(
    const SubmitGateEvidence& evidence,
    const SubmitFlightGuard& guard) noexcept;

const char* scratch_error_string(ScratchError error) noexcept;

}  // namespace pne::gcn8
