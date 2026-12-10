#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
#include "frame_capture_evidence.h"
using namespace pne::gcn8;
int main() {
  DisplaySurface s{(std::int32_t)0x88000000u, 0, 3840, 2160, 3840};
  std::vector<std::uint8_t> a(display_surface_bytes(s), 0x11), b = a;
  b[0] = 0x22;
  FrameCaptureInput in; in.surface = s; in.layout_proven = true;
  in.registration_generation = 7; in.registered_buffer_count = 3;
  in.previous_buffer = a.data(); in.current_buffer = b.data();
  in.buffer_bytes = a.size(); in.previous_index = 0; in.current_index = 1;
  in.previous_sequence = 41; in.current_sequence = 42;
  in.previous_timestamp_us = 1000000; in.current_timestamp_us = 1016667;
  std::uint8_t ta[64*64*4], tb[64*64*4];
  auto r = frame_capture_coherent_two_frames(in, ta, tb, sizeof(ta));
  assert(r.coherent && r.previous_pixels == 4096 && r.current_pixels == 4096);
  assert(r.evidence.previous.coherent && r.evidence.current.sequence == 42);
  assert(pixels_export_gate(r, true).ready_for_neural_fg_wiring);
  assert(!pixels_export_gate(r, false).ready_for_neural_fg_wiring);
  in.layout_proven = false;
  assert(!frame_capture_coherent_two_frames(in, ta, tb, sizeof(ta)).coherent);
  in.layout_proven = true; in.current_sequence = 44;
  assert(!frame_capture_coherent_two_frames(in, ta, tb, sizeof(ta)).coherent);
  in.current_sequence = 42; in.current_buffer = a.data();
  assert(!frame_capture_coherent_two_frames(in, ta, tb, sizeof(ta)).coherent);
  return 0;
}
