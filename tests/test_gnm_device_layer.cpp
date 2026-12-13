#include "gnm_device_layer.h"
#include "gnm_gpu_probe.h"

#include <cassert>
#include <cstdio>

using namespace pne::gcn8;

int main() {
    // Arena: single garlic block, code 256-aligned, 2 MiB total.
    DeviceArenaRequest req{};
    req.cmdbuf_bytes = 4096 * 4;
    req.code_bytes = 15460;
    req.table_bytes = 4096;
    req.staging_bytes = 256 * 256 * 4;
    DeviceArenaLayout arena{};
    assert(build_device_arena(req, &arena) == GnmDeviceError::none);
    assert(arena.cmdbuf_offset == 0);
    assert((arena.code_offset & 255) == 0);
    assert((arena.fence_offset & 7) == 0);
    assert(arena.total_bytes == 2ull * 1024 * 1024);
    assert(arena.memory_type == 3 && arena.protection == 0x33);
    req.cmdbuf_bytes = 0;
    assert(build_device_arena(req, &arena) == GnmDeviceError::bad_size);
    req.cmdbuf_bytes = 64ull * 1024 * 1024;
    assert(build_device_arena(req, &arena) == GnmDeviceError::bad_size);
    assert(build_device_arena(req, nullptr) ==
           GnmDeviceError::null_input);

    // Fence: CS_DONE data64, nonzero sequence, address rules.
    FencePlan fence{};
    assert(build_fence_plan(0x100000, 7, &fence) == GnmDeviceError::none);
    assert(fence.event_type == 0x2f && fence.data_sel == 2);
    assert(fence.eop_dwords == 6 && fence.wait_mem_dwords == 7);
    assert(build_fence_plan(0x100004, 7, &fence) ==
           GnmDeviceError::bad_address);
    assert(build_fence_plan(1ull << 48, 7, &fence) ==
           GnmDeviceError::bad_address);
    assert(build_fence_plan(0x100000, 0, &fence) ==
           GnmDeviceError::bad_size);

    // Submission: 19 stages, fences between, final EOP.
    SubmissionPlan sub{};
    assert(build_submission_plan(19, 4096, 0, false, &sub) ==
           GnmDeviceError::none);
    assert(sub.total_dwords == 19 * 41 + 18 * 13 + 6);
    assert(sub.dcb_size_bytes == sub.total_dwords * 4);
    assert(sub.submit_done_required);
    assert(build_submission_plan(19, 100, 0, false, &sub) ==
           GnmDeviceError::cmdbuf_too_small);
    assert(build_submission_plan(0, 4096, 0, false, &sub) ==
           GnmDeviceError::bad_size);
    // Scratch blocks until device-qualified.
    assert(build_submission_plan(19, 4096, 256, false, &sub) ==
           GnmDeviceError::scratch_unqualified);
    assert(build_submission_plan(19, 4096, 256, true, &sub) ==
           GnmDeviceError::none);

    // Blit: bubble staging rows into a linear 1080p frame.
    BlitPlan blit{};
    assert(build_blit_plan(96, 96, 96 * 4, 1920 * 4, true, &blit) ==
           GnmDeviceError::none);
    assert(blit.packets == 96 && blit.cmdbuf_dwords == 96 * 7);
    assert(blit.bytes_copied == 96ull * 96 * 4);
    assert(build_blit_plan(96, 96, 96 * 4, 1920 * 4, false, &blit) ==
           GnmDeviceError::bad_blit_geometry);
    assert(build_blit_plan(1920, 1080, 1920 * 4, 1920 * 4, true,
                           &blit) == GnmDeviceError::none);
    assert(blit.packets == 1080);
    assert(build_blit_plan(0, 96, 384, 7680, true, &blit) ==
           GnmDeviceError::bad_blit_geometry);
    assert(build_blit_plan(96, 96, 100, 7680, true, &blit) ==
           GnmDeviceError::bad_blit_geometry);

    // GPU probe fence DCB: exact EVENT_WRITE_EOP encoding
    // (opengnm drawcommandbuffer.c / test_drawcmd layout).
    std::uint32_t dcb[kGpuProbeDcbDwords] = {};
    assert(build_gpu_probe_fence_dcb(0x0000000123456780ull,
                                     0x1122334455667788ull, dcb) ==
           GpuProbeError::none);
    assert(dcb[0] == ((3u << 30) | (4u << 16) | (0x47u << 8)));
    assert(dcb[1] == (0x14u | (5u << 8)));
    assert(dcb[2] == 0x23456780u);
    assert(dcb[3] == (0x1u | (3u << 24) | (2u << 29)));
    assert(dcb[4] == 0x55667788u && dcb[5] == 0x11223344u);
    assert(build_gpu_probe_fence_dcb(0, 1, dcb) ==
           GpuProbeError::bad_label_address);
    assert(build_gpu_probe_fence_dcb(0x100004, 1, dcb) ==
           GpuProbeError::bad_label_address);
    assert(build_gpu_probe_fence_dcb(1ull << 48, 1, dcb) ==
           GpuProbeError::bad_label_address);
    assert(build_gpu_probe_fence_dcb(0x100000, 0, dcb) ==
           GpuProbeError::bad_value);
    assert(build_gpu_probe_fence_dcb(0x100000, 1, nullptr) ==
           GpuProbeError::null_input);
    assert(kGpuProbeArenaBytes == 2ull * 1024 * 1024);
    assert((kGpuProbeLabelOffset & 7) == 0);
    assert(kGpuProbeFenceValue != 0);

    // Probe verdict: nothing proven by default; descriptor
    // and hook-submit blockers are evidence-fed, not
    // structural (no permanent mask).
    const std::uint32_t evidence_blockers =
        kGpuProbeBlockerEnhanceShaderAbsent |
        kGpuProbeBlockerDisplayDescriptorUnqualified |
        kGpuProbeBlockerHookSubmitUnproven;
    GpuProbeVerdict verdict = evaluate_gpu_probe(GpuProbeSteps{});
    assert(verdict.proven_mask == 0);
    assert((verdict.blockers & evidence_blockers) ==
           evidence_blockers);
    assert(verdict.blockers & kGpuProbeBlockerArenaUnproven);
    assert(verdict.blockers & kGpuProbeBlockerFenceUnproven);
    // Full success proves arena/submit/fence only.
    GpuProbeSteps steps{};
    steps.resolved_mask = kGpuProbeSymAll;
    steps.submits_allowed = 1;
    steps.alloc_result = steps.map_result = 0;
    steps.cpu_rw_ok = true;
    steps.submit_result = steps.submit_done_result = 0;
    steps.label_seen = true;
    verdict = evaluate_gpu_probe(steps);
    assert(verdict.proven_mask ==
           (kGpuProbeProvenArena | kGpuProbeProvenSubmit |
            kGpuProbeProvenFence));
    assert(verdict.blockers == evidence_blockers);
    // Same-load evidence clears descriptor + hook-submit:
    // only the shader-absent registry bit remains (the
    // bridge plan clears it; the .sb is embedded).
    steps.descriptor_qualified = true;
    steps.hook_submit_proven = true;
    verdict = evaluate_gpu_probe(steps);
    assert(verdict.proven_mask ==
           (kGpuProbeProvenArena | kGpuProbeProvenSubmit |
            kGpuProbeProvenFence | kGpuProbeProvenDescriptor |
            kGpuProbeProvenHookSubmit));
    assert(verdict.blockers ==
           kGpuProbeBlockerEnhanceShaderAbsent);
    // Evidence without the fence that ordered it is refused.
    steps.label_seen = false;
    verdict = evaluate_gpu_probe(steps);
    assert(!(verdict.proven_mask & kGpuProbeProvenDescriptor));
    assert(!(verdict.proven_mask & kGpuProbeProvenHookSubmit));
    assert(verdict.blockers & kGpuProbeBlockerFenceUnproven);
    steps.label_seen = true;
    steps.descriptor_qualified = false;
    steps.hook_submit_proven = false;
    // Label timeout: arena/submit proven, fence not.
    steps.label_seen = false;
    verdict = evaluate_gpu_probe(steps);
    assert(!(verdict.proven_mask & kGpuProbeProvenFence));
    assert(verdict.blockers & kGpuProbeBlockerFenceUnproven);
    // Alloc failure proves nothing downstream.
    steps.alloc_result = -1;
    steps.label_seen = true;
    verdict = evaluate_gpu_probe(steps);
    assert(verdict.proven_mask == 0);

    // One-shot gate.
    GpuProbeGate gate{};
    assert(gpu_probe_gate_try_begin(&gate));
    assert(!gpu_probe_gate_try_begin(&gate));
    assert(!gpu_probe_gate_try_begin(nullptr));
    // allowed!=1 with submit NOT_RUN rearms; a submitted
    // probe never rearms.
    GpuProbeSteps not_allowed{};
    not_allowed.submits_allowed = 0;
    assert(gpu_probe_gate_rearm_if_not_submitted(&gate,
                                                  not_allowed));
    assert(gpu_probe_gate_try_begin(&gate));
    GpuProbeSteps submitted = not_allowed;
    submitted.submit_result = 0;
    assert(!gpu_probe_gate_rearm_if_not_submitted(&gate,
                                                   submitted));
    GpuProbeSteps allowed = not_allowed;
    allowed.submits_allowed = 1;
    assert(!gpu_probe_gate_rearm_if_not_submitted(&gate, allowed));

    std::printf("gnm_device_layer ok\n");
    return 0;
}
