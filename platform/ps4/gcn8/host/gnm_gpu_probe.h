#pragma once
#include <cstdint>

namespace pne::gcn8 {

// Minimal GPU proof probe contract (host logic only; the
// plugin performs the device calls and reports step codes).
//
// Purpose: prove, on device and behind the Up+X toggle, the
// three things CPU enhance cannot scale without -- a garlic
// arena the plugin itself allocated/mapped, an EOP fence the
// GPU writes, and a DCB of our own submitted from the plugin
// -- without touching the title's buffers or display buffer,
// and without dispatching any shader.
//
// Evidence (pinned OpenGNM in opengnm/):
// - Arena: tests/hardware_smoke.c allocates one 2 MiB block,
//   2 MiB alignment, WC_GARLIC (3), protection CPU R/W + GPU
//   R/W (0x01|0x02|0x10|0x20), cmdbuf at the mapped base,
//   EOP label at the tail, CPU polls the label. The menu app
//   (installer/menu_app.cpp) uses the same libkernel calls.
// - Fence DCB: the smoke test's only GPU work is one
//   EVENT_WRITE_EOP packet (CACHE_FLUSH_AND_INV_TS_EVENT
//   0x14, SEND_DATA64); encoding below mirrors
//   sceGnmDrawCmdEventWriteEop (src/drawcommandbuffer.c,
//   pm4/sid.h, gnm_types.h) dword for dword.
// - Submit: sceGnmSubmitCommandBuffers(1, addrs, sizes, NULL,
//   NULL) then sceGnmSubmitDone (gnmdriver.h, smoke test);
//   sceGnmAreSubmitsAllowed is the evidenced query. The
//   plugin imports these directly (-lSceGnmDriver, same
//   binding as the device-proven flip hook): runtime
//   LoadStartModule+dlsym on libSceGnmDriver.sprx resolved
//   0/3 on device 2026-12-09 (arena alloc/map fine), so the
//   module-name/load path was the failure, not the symbols.
//   A missing stub export now fails the PRX link in CI,
//   before deploy -- fail-closed.
//
// Descriptor / hook-submit blockers are evidence-fed, not
// structural: they clear only from measured same-load
// evidence reported through GpuProbeSteps (exact own-surface
// self-test pass for the raw-buffer V# descriptor ABI --
// image_enhance is pointwise on the raw scan, so the display
// descriptor is the same V# over the raw surface bytes, no
// tiled descriptor exists to qualify -- and a fence label
// written by a DCB submitted post-flip from the hook). The
// probe DCB is pre-staged on the input thread and submitted
// once, post-flip from the hook (gpu_hook_submit.h); it
// writes only our own label. Display submit ordering vs
// scanout stays a separate gate (gpu_display_enhance.h).

inline constexpr std::uint64_t kGpuProbeArenaBytes =
    2ull * 1024 * 1024;
inline constexpr std::uint64_t kGpuProbeArenaAlignment =
    2ull * 1024 * 1024;
inline constexpr std::int32_t kGpuProbeMemoryType = 3;  // WC_GARLIC
inline constexpr std::int32_t kGpuProbeProtection = 0x33;
inline constexpr std::uint64_t kGpuProbeLabelOffset =
    kGpuProbeArenaBytes - sizeof(std::uint64_t);
inline constexpr std::uint32_t kGpuProbeDcbDwords = 6;
// Nonzero label value ("PNEGPUF1"): a stale/zero label can
// never read as done.
inline constexpr std::uint64_t kGpuProbeFenceValue =
    0x504e454750554631ull;
// Step code for a step that never ran (distinct from any
// plausible driver error); anything nonzero is unproven.
inline constexpr std::int32_t kGpuProbeStepNotRun = 0x7fffffff;

enum class GpuProbeError {
    none,
    null_input,
    bad_label_address,
    bad_value,
};

// The 6-dword EVENT_WRITE_EOP DCB, fail-closed on a null,
// unaligned or >= 2^48 label address and on a zero value.
GpuProbeError build_gpu_probe_fence_dcb(
    std::uint64_t label_gpu_addr, std::uint64_t value,
    std::uint32_t out_dwords[kGpuProbeDcbDwords]) noexcept;

enum GpuProbeSymbol : std::uint32_t {
    kGpuProbeSymAreSubmitsAllowed = 1u << 0,
    kGpuProbeSymSubmitCommandBuffers = 1u << 1,
    kGpuProbeSymSubmitDone = 1u << 2,
    kGpuProbeSymAll = (1u << 3) - 1,
};

// Raw step outcomes as reported by the device layer.
struct GpuProbeSteps {
    std::uint32_t resolved_mask = 0;
    std::int32_t submits_allowed = 0;  // raw query return
    std::int32_t alloc_result = kGpuProbeStepNotRun;
    std::int32_t map_result = kGpuProbeStepNotRun;
    bool cpu_rw_ok = false;
    std::int32_t submit_result = kGpuProbeStepNotRun;
    std::int32_t submit_done_result = kGpuProbeStepNotRun;
    bool label_seen = false;
    std::uint32_t elapsed_us = 0;
    // Same-load evidence beyond the fence probe. Both default
    // false; nothing asserts them by construction.
    // descriptor_qualified: exact own-surface image_enhance
    // self-test pass (submit/done 0, label, mismatches=0,
    // table < 4 GiB; pne_descriptor_qualified).
    bool descriptor_qualified = false;
    // hook_submit_proven: a DCB submitted post-flip from the
    // submit hook (allowed==1 rechecked there) wrote its
    // fence label. A submit from any other context, or a
    // label timeout, never sets this.
    bool hook_submit_proven = false;
};

enum GpuProbeProven : std::uint32_t {
    kGpuProbeProvenArena = 1u << 0,
    kGpuProbeProvenSubmit = 1u << 1,
    kGpuProbeProvenFence = 1u << 2,
    kGpuProbeProvenDescriptor = 1u << 3,
    kGpuProbeProvenHookSubmit = 1u << 4,
};

// What still blocks a GPU enhance dispatch after the probe.
// Shader-absent clears in the bridge plan when the embedded
// .sb is present; descriptor/hook-submit clear only from the
// evidence fields above. No bit is permanent.
enum GpuProbeBlocker : std::uint32_t {
    kGpuProbeBlockerSymbolsUnresolved = 1u << 0,
    kGpuProbeBlockerSubmitsNotAllowed = 1u << 1,
    kGpuProbeBlockerArenaUnproven = 1u << 2,
    kGpuProbeBlockerFenceUnproven = 1u << 3,
    kGpuProbeBlockerEnhanceShaderAbsent = 1u << 4,
    kGpuProbeBlockerDisplayDescriptorUnqualified = 1u << 5,
    kGpuProbeBlockerHookSubmitUnproven = 1u << 6,
};

struct GpuProbeVerdict {
    std::uint32_t proven_mask = 0;
    std::uint32_t blockers = 0;
};

GpuProbeVerdict evaluate_gpu_probe(const GpuProbeSteps& steps) noexcept;

// One-shot guard: the probe allocates/submits at most once
// per plugin load, whatever the toggle does afterwards.
struct GpuProbeGate {
    bool attempted = false;
};

bool gpu_probe_gate_try_begin(GpuProbeGate* gate) noexcept;
// A probe that never submitted because AreSubmitsAllowed != 1
// at the single sampled instant must not burn the one-shot:
// that answer is contextual/transient evidence, not proof
// submits are impossible. Rearm only when no submit was
// attempted; once a DCB may have reached the GPU the gate
// stays latched. Returns true when rearmed.
bool gpu_probe_gate_rearm_if_not_submitted(
    GpuProbeGate* gate, const GpuProbeSteps& steps) noexcept;

}  // namespace pne::gcn8
