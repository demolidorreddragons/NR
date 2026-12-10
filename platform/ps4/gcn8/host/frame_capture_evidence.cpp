#include "frame_capture_evidence.h"
namespace pne::gcn8 {
namespace {
std::uint64_t checksum(const std::uint8_t* p, std::size_t n) noexcept {
  std::uint64_t h = 1469598103934665603ull;
  for (std::size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
  return h;
}
bool index_in_range(const FrameCaptureInput& in, std::int32_t idx) noexcept {
  return idx >= in.start_index &&
         idx < in.start_index + static_cast<std::int32_t>(in.registered_buffer_count);
}
}  // namespace
FrameCaptureResult frame_capture_coherent_two_frames(
    const FrameCaptureInput& in, std::uint8_t* prev_tile,
    std::uint8_t* cur_tile, std::size_t tile_bytes) noexcept {
  FrameCaptureResult r;
  const std::size_t need = static_cast<std::size_t>(in.tile_width) * in.tile_height * 4;
  if (!in.layout_proven) { r.blocker = "layout_unproven"; return r; }
  if (!display_surface_qualified(in.surface) || in.registration_generation == 0 ||
      in.registered_buffer_count < 2 || !in.previous_buffer || !in.current_buffer ||
      in.previous_buffer == in.current_buffer || !prev_tile || !cur_tile ||
      in.tile_width == 0 || in.tile_height == 0 || in.tile_width > 256 ||
      in.tile_height > 256 || tile_bytes < need ||
      in.buffer_bytes < display_surface_bytes(in.surface)) {
    r.blocker = "registration_or_surface_unqualified"; return r;
  }
  if (!index_in_range(in, in.previous_index) || !index_in_range(in, in.current_index) ||
      in.previous_index == in.current_index ||
      in.current_sequence != in.previous_sequence + 1 ||
      in.previous_timestamp_us == 0 ||
      in.current_timestamp_us <= in.previous_timestamp_us ||
      in.current_timestamp_us - in.previous_timestamp_us > 100000) {
    r.blocker = "frames_not_consecutive"; return r;
  }
  r.previous_pixels = display_read_tile_rgba8(
      in.surface, in.layout, in.previous_buffer, in.buffer_bytes,
      in.tile_x, in.tile_y, in.tile_width, in.tile_height, prev_tile,
      in.tile_width * 4);
  r.current_pixels = display_read_tile_rgba8(
      in.surface, in.layout, in.current_buffer, in.buffer_bytes,
      in.tile_x, in.tile_y, in.tile_width, in.tile_height, cur_tile,
      in.tile_width * 4);
  const std::uint32_t want = in.tile_width * in.tile_height;
  if (r.previous_pixels != want || r.current_pixels != want) {
    r.blocker = "tile_read_incomplete"; return r;
  }
  r.previous_checksum = checksum(prev_tile, need);
  r.current_checksum = checksum(cur_tile, need);
  r.coherent = true; r.blocker = "none";
  auto fill = [&](FrameGenCapturedFrameEvidence& e, std::uint64_t seq,
                  std::uint64_t ts, std::int32_t idx) {
    e.capture_complete = true; e.coherent = true; e.sequence = seq;
    e.timestamp_us = ts; e.buffer_index = idx;
    e.registration_generation = in.registration_generation;
    e.surface = in.surface;
  };
  fill(r.evidence.previous, in.previous_sequence, in.previous_timestamp_us, in.previous_index);
  fill(r.evidence.current, in.current_sequence, in.current_timestamp_us, in.current_index);
  return r;
}
PixelsExportGate pixels_export_gate(const FrameCaptureResult& c,
                                    bool audited) noexcept {
  PixelsExportGate g; g.pixels_coherent = c.coherent;
  g.audited_export_verified = audited;
  g.ready_for_neural_fg_wiring = c.coherent && audited;
  g.blocker = g.ready_for_neural_fg_wiring ? "none" :
      (!c.coherent ? c.blocker : "audited_export_unverified");
  return g;
}
}  // namespace pne::gcn8
