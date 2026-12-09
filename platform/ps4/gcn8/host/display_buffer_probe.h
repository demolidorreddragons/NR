#pragma once
#include <cstdint>
namespace pne::gcn8 {
// Read-only capture of sceVideoOutRegisterBuffers metadata.
// Signature/attribute layout evidenced in public shadPS4 source:
// (handle, startIndex, addresses, bufferNum, attribute) with
// attribute {pixelFormat, tilingMode, aspectRatio, width, height,
// pitchInPixel, option, reserved0, reserved1}; tiling 0=tile,
// 1=linear. Addresses never cross this boundary: only a null
// count. No pixel is read or written; identity for a later
// overlay still needs on-device proof of coherency/scanout.
struct DisplayBufferSample {
  std::int32_t handle = 0, start_index = 0, buffer_num = 0;
  std::uint32_t null_address_count = 0;
  bool attribute_present = false;
  std::int32_t pixel_format = 0, tiling_mode = 0, aspect_ratio = 0;
  std::uint32_t width = 0, height = 0, pitch_in_pixel = 0, option = 0;
  std::int32_t result = 0;
};
struct DisplayBufferState {
  std::uint64_t registrations = 0, invalid = 0, failed = 0;
  std::uint64_t attribute_changes = 0;
  DisplayBufferSample last{};
  bool started = false;
};
// True when caller should log (every registration: they are rare).
bool display_buffer_observe(DisplayBufferState* state,
                            const DisplayBufferSample& sample) noexcept;
}  // namespace pne::gcn8
