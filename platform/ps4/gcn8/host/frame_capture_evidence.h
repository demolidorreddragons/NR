#pragma once
#include <cstddef>
#include <cstdint>
#include "display_overlay.h"
#include "frame_generator_presentation.h"
namespace pne::gcn8 {
// Coherent pixel-capture path: reads a bounded tile from two
// consecutive registered display buffers through the qualified
// layout and only then emits FrameGenCaptureEvidence. This is
// evidence construction, not presentation: caller must still
// prove scanout timing/layout on device; layout argument is
// that claimed proof and is recorded, never guessed here.
struct FrameCaptureInput {
  DisplaySurface surface{};
  DisplayGpuMode layout = DisplayGpuMode::neo;
  bool layout_proven = false;
  std::uint64_t registration_generation = 0;
  std::uint32_t registered_buffer_count = 0;
  std::int32_t start_index = 0;
  const std::uint8_t* previous_buffer = nullptr;
  const std::uint8_t* current_buffer = nullptr;
  std::uint64_t buffer_bytes = 0;
  std::int32_t previous_index = -1;
  std::int32_t current_index = -1;
  std::uint64_t previous_sequence = 0;
  std::uint64_t current_sequence = 0;
  std::uint64_t previous_timestamp_us = 0;
  std::uint64_t current_timestamp_us = 0;
  std::uint32_t tile_x = 0, tile_y = 0, tile_width = 64, tile_height = 64;
};
struct FrameCaptureResult {
  bool coherent = false;
  std::uint32_t previous_pixels = 0, current_pixels = 0;
  std::uint64_t previous_checksum = 0, current_checksum = 0;
  FrameGenCaptureEvidence evidence{};
  const char* blocker = "capture_unproven";
};
// out tiles are RGBA8, tile_width*tile_height*4 bytes each.
FrameCaptureResult frame_capture_coherent_two_frames(
    const FrameCaptureInput& in, std::uint8_t* previous_tile,
    std::uint8_t* current_tile, std::size_t tile_bytes) noexcept;
// Neural/FG readiness gate: pixels + audited export only.
// Never authorizes presentation/dispatch by itself.
struct PixelsExportGate {
  bool pixels_coherent = false;
  bool audited_export_verified = false;
  bool ready_for_neural_fg_wiring = false;
  const char* blocker = "pixels_or_export_unproven";
};
PixelsExportGate pixels_export_gate(const FrameCaptureResult& capture,
                                    bool audited_export_verified) noexcept;
}  // namespace pne::gcn8
