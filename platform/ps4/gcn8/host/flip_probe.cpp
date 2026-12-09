#include "flip_probe.h"
namespace pne::gcn8 {
bool flip_probe_observe(FlipProbeState* s,
                        const FlipProbeSample& in,
                        std::uint64_t log_every) noexcept {
  if (!s) return false;
  if (in.timestamp_us == 0 || in.submit_count == 0 ||
      (s->started && in.timestamp_us <= s->last_timestamp_us)) {
    ++s->invalid_samples;
    return false;
  }
  const bool first = !s->started;
  if (first) {
    s->submit_count_min = s->submit_count_max = in.submit_count;
    s->dcb_total_min = s->dcb_total_max = in.dcb_total_bytes;
    s->ccb_total_min = s->ccb_total_max = in.ccb_total_bytes;
    s->video_out_handle_first = in.video_out_handle;
    s->flip_mode_first = in.flip_mode;
    s->flip_arg_first = in.flip_arg;
    s->started = true;
  } else {
    if (in.submit_count < s->submit_count_min) s->submit_count_min = in.submit_count;
    if (in.submit_count > s->submit_count_max) s->submit_count_max = in.submit_count;
    if (in.dcb_total_bytes < s->dcb_total_min) s->dcb_total_min = in.dcb_total_bytes;
    if (in.dcb_total_bytes > s->dcb_total_max) s->dcb_total_max = in.dcb_total_bytes;
    if (in.ccb_total_bytes < s->ccb_total_min) s->ccb_total_min = in.ccb_total_bytes;
    if (in.ccb_total_bytes > s->ccb_total_max) s->ccb_total_max = in.ccb_total_bytes;
    if (in.video_out_handle != s->video_out_handle_first) ++s->video_out_handle_changes;
    if (in.flip_mode != s->flip_mode_first) ++s->flip_mode_changes;
    if (in.flip_arg != s->flip_arg_last) ++s->flip_arg_changes;
    if (in.display_buffer_index == s->last_display_index) ++s->repeated_display_index;
  }
  if (in.dcb_max_bytes > s->dcb_max_bytes) s->dcb_max_bytes = in.dcb_max_bytes;
  if (in.ccb_max_bytes > s->ccb_max_bytes) s->ccb_max_bytes = in.ccb_max_bytes;
  if (in.null_gpu_addr_count) ++s->null_gpu_addr_flips;
  if (in.zero_size_count) ++s->zero_size_flips;
  if (in.arrays_truncated) ++s->truncated_flips;
  if (in.display_buffer_index > s->display_index_max) s->display_index_max = in.display_buffer_index;
  if (in.display_buffer_index < 64) s->display_index_mask |= 1ull << in.display_buffer_index;
  s->flip_arg_last = in.flip_arg;
  s->last_timestamp_us = in.timestamp_us;
  s->last_display_index = in.display_buffer_index;
  ++s->flips;
  return first || (log_every && s->flips % log_every == 0);
}
}  // namespace pne::gcn8
