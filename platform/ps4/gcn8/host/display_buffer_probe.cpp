#include "display_buffer_probe.h"
namespace pne::gcn8 {
bool display_buffer_observe(DisplayBufferState* st,
                            const DisplayBufferSample& s) noexcept {
  if (!st) return false;
  const bool valid = s.attribute_present && s.buffer_num >= 1 &&
      s.buffer_num <= 16 && s.start_index >= 0 && s.start_index <= 15 &&
      s.null_address_count == 0 && s.width > 0 && s.width <= 8192 &&
      s.height > 0 && s.height <= 8192 && s.pitch_in_pixel >= s.width &&
      s.pitch_in_pixel <= 16384 &&
      (s.tiling_mode == 0 || s.tiling_mode == 1);
  if (!valid) { ++st->invalid; return true; }
  if (s.result < 0) ++st->failed;
  if (st->started && (st->last.width != s.width ||
      st->last.height != s.height ||
      st->last.pitch_in_pixel != s.pitch_in_pixel ||
      st->last.tiling_mode != s.tiling_mode ||
      st->last.pixel_format != s.pixel_format))
    ++st->attribute_changes;
  st->last = s; st->started = true; ++st->registrations;
  return true;
}
}  // namespace pne::gcn8
