#pragma once
#include <cstdint>
namespace pne::gcn8 {
// Read-only probe over ONLY the metadata the evidenced
// sceGnmSubmitAndFlipCommandBuffers hook already receives
// (plugin/main.c): submit count, DCB/CCB size totals/maxima and
// null/zero counts (addresses themselves never cross, are never
// dereferenced), videoOutHandle, displayBufferIndex, flipMode,
// flipArg. It cannot and does not identify the display buffer
// base, pitch, format or tiling: no such evidence exists in the
// repo, so no image write is derived from this probe. Its job
// is to produce the on-device log that qualifies (or refutes)
// the next step toward the first visible effect.
struct FlipProbeSample {
  std::uint64_t timestamp_us = 0;
  std::uint32_t submit_count = 0;
  std::uint64_t dcb_total_bytes = 0;
  std::uint32_t dcb_max_bytes = 0;
  std::uint64_t ccb_total_bytes = 0;
  std::uint32_t ccb_max_bytes = 0;
  std::uint32_t null_gpu_addr_count = 0;
  std::uint32_t zero_size_count = 0;
  std::uint32_t video_out_handle = 0;
  std::uint32_t display_buffer_index = 0;
  std::uint32_t flip_mode = 0;
  std::int64_t flip_arg = 0;
  bool arrays_truncated = false;  // count over probe cap: sizes unread
};
struct FlipProbeState {
  std::uint64_t flips = 0;
  std::uint64_t invalid_samples = 0;
  std::uint32_t submit_count_min = 0, submit_count_max = 0;
  std::uint64_t dcb_total_min = 0, dcb_total_max = 0;
  std::uint64_t ccb_total_min = 0, ccb_total_max = 0;
  std::uint32_t dcb_max_bytes = 0, ccb_max_bytes = 0;
  std::uint64_t null_gpu_addr_flips = 0, zero_size_flips = 0;
  std::uint64_t truncated_flips = 0;
  std::uint32_t video_out_handle_first = 0;
  std::uint64_t video_out_handle_changes = 0;
  std::uint32_t display_index_max = 0;
  std::uint64_t display_index_mask = 0;  // indices <64 seen
  std::uint64_t repeated_display_index = 0;
  std::uint32_t flip_mode_first = 0;
  std::uint64_t flip_mode_changes = 0;
  std::int64_t flip_arg_first = 0, flip_arg_last = 0;
  std::uint64_t flip_arg_changes = 0;
  std::uint64_t last_timestamp_us = 0;
  std::uint32_t last_display_index = 0;
  bool started = false;
};
// Returns true when a summary should be logged (first valid
// flip, then every log_every valid flips; 0 disables periodic).
// Invalid samples (zero/non-monotonic timestamp, submit_count
// zero) are counted and never qualify anything.
bool flip_probe_observe(FlipProbeState* state,
                        const FlipProbeSample& sample,
                        std::uint64_t log_every) noexcept;
}  // namespace pne::gcn8
