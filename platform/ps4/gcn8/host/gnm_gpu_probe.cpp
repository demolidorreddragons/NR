#include "gnm_gpu_probe.h"

namespace pne::gcn8 {
namespace {

// PM4 constants from opengnm/include/pm4/sid.h and
// opengnm/include/gnm_types.h; field layout mirrors
// sceGnmDrawCmdEventWriteEop in src/drawcommandbuffer.c.
constexpr std::uint32_t kPkt3Type = 3u << 30;
constexpr std::uint32_t kPkt3EventWriteEop = 0x47;
constexpr std::uint32_t kEventCacheFlushAndInvTs = 0x14;
constexpr std::uint32_t kEventIndexTs = 5;
constexpr std::uint32_t kEopIntSelSendAfterConfirm = 3;
constexpr std::uint32_t kEopDataSelSendData64 = 2;


bool step_ok(std::int32_t result) { return result == 0; }

}  // namespace

GpuProbeError build_gpu_probe_fence_dcb(
    std::uint64_t label_gpu_addr, std::uint64_t value,
    std::uint32_t out_dwords[kGpuProbeDcbDwords]) noexcept {
    if (!out_dwords) return GpuProbeError::null_input;
    if (label_gpu_addr == 0 || (label_gpu_addr & 7u) != 0 ||
        label_gpu_addr >= (1ull << 48))
        return GpuProbeError::bad_label_address;
    if (value == 0) return GpuProbeError::bad_value;
    // PKT3(opcode, count=4, predicate=0), then event/index,
    // label address lo/hi with dst/int/data selects, value.
    out_dwords[0] = kPkt3Type | (4u << 16) |
                    (kPkt3EventWriteEop << 8);
    out_dwords[1] = kEventCacheFlushAndInvTs |
                    (kEventIndexTs << 8);
    out_dwords[2] =
        static_cast<std::uint32_t>(label_gpu_addr & 0xffffffffu);
    out_dwords[3] =
        static_cast<std::uint32_t>((label_gpu_addr >> 32) & 0xffffu) |
        (kEopIntSelSendAfterConfirm << 24) |
        (kEopDataSelSendData64 << 29);
    out_dwords[4] =
        static_cast<std::uint32_t>(value & 0xffffffffu);
    out_dwords[5] =
        static_cast<std::uint32_t>((value >> 32) & 0xffffffffu);
    return GpuProbeError::none;
}

GpuProbeVerdict evaluate_gpu_probe(
    const GpuProbeSteps& steps) noexcept {
    GpuProbeVerdict verdict{};
    // Shader presence is a registry fact the bridge plan
    // clears; descriptor/hook-submit are evidence below.
    verdict.blockers = kGpuProbeBlockerEnhanceShaderAbsent;
    if ((steps.resolved_mask & kGpuProbeSymAll) != kGpuProbeSymAll)
        verdict.blockers |= kGpuProbeBlockerSymbolsUnresolved;
    if (steps.submits_allowed != 1)
        verdict.blockers |= kGpuProbeBlockerSubmitsNotAllowed;
    const bool arena = step_ok(steps.alloc_result) &&
                       step_ok(steps.map_result) && steps.cpu_rw_ok;
    if (arena) {
        verdict.proven_mask |= kGpuProbeProvenArena;
    } else {
        verdict.blockers |= kGpuProbeBlockerArenaUnproven;
    }
    // SubmitDone is not called from the hook (0.26); the
    // fence label below is the completion proof, so a
    // NOT_RUN done with a seen label still proves submit.
    const bool submit = arena && step_ok(steps.submit_result) &&
                        (step_ok(steps.submit_done_result) ||
                         (steps.submit_done_result ==
                              kGpuProbeStepNotRun &&
                          steps.label_seen));
    if (submit) verdict.proven_mask |= kGpuProbeProvenSubmit;
    if (submit && steps.label_seen) {
        verdict.proven_mask |= kGpuProbeProvenFence;
    } else {
        verdict.blockers |= kGpuProbeBlockerFenceUnproven;
    }
    // Descriptor proof is meaningless without the fence that
    // ordered the self-test verify: a qualified claim with no
    // proven fence in this load stays blocked.
    if (steps.descriptor_qualified &&
        (verdict.proven_mask & kGpuProbeProvenFence) != 0) {
        verdict.proven_mask |= kGpuProbeProvenDescriptor;
    } else {
        verdict.blockers |=
            kGpuProbeBlockerDisplayDescriptorUnqualified;
    }
    if (steps.hook_submit_proven &&
        (verdict.proven_mask & kGpuProbeProvenFence) != 0) {
        verdict.proven_mask |= kGpuProbeProvenHookSubmit;
    } else {
        verdict.blockers |= kGpuProbeBlockerHookSubmitUnproven;
    }
    return verdict;
}

bool gpu_probe_gate_try_begin(GpuProbeGate* gate) noexcept {
    if (!gate || gate->attempted) return false;
    gate->attempted = true;
    return true;
}

bool gpu_probe_gate_rearm_if_not_submitted(
    GpuProbeGate* gate, const GpuProbeSteps& steps) noexcept {
    if (!gate || !gate->attempted) return false;
    if (steps.submits_allowed == 1) return false;
    if (steps.submit_result != kGpuProbeStepNotRun ||
        steps.submit_done_result != kGpuProbeStepNotRun)
        return false;
    gate->attempted = false;
    return true;
}

}  // namespace pne::gcn8
