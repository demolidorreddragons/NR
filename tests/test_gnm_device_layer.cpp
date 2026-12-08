#include "gnm_device_layer.h"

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

    std::printf("gnm_device_layer ok\n");
    return 0;
}
