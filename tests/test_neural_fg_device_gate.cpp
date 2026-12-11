#include "neural_fg_device_gate.h"
#include <cassert>
#include <cstring>
#include <string>
int main() {
  PneNeuralFgGateInput in{1,1,1,1,1,1,0};
  assert(!pne_neural_fg_gate_ready(&in));
  assert(std::string(pne_neural_fg_gate_blocker(&in)) == "export_unverified");
  in.export_verified = 1;
  assert(pne_neural_fg_gate_ready(&in));
  in.pixels_tile_read_ok = 0;
  assert(std::string(pne_neural_fg_gate_blocker(&in)) == "pixels_unproven");
  assert(!pne_neural_fg_gate_ready(nullptr));
  uint8_t buf[64 * 64 * 4];
  std::memset(buf, 0x5a, sizeof(buf));
  uint64_t a = 0, b = 0;
  assert(pne_pixels_tile_checksum(buf, 64, 64, 64, 0, 0, 64, 64, &a));
  buf[0] ^= 1;
  assert(pne_pixels_tile_checksum(buf, 64, 64, 64, 0, 0, 64, 64, &b));
  assert(a != b);
  assert(!pne_pixels_tile_checksum(buf, 64, 64, 64, 32, 0, 64, 64, &a));
  assert(!pne_pixels_tile_checksum(nullptr, 64, 64, 64, 0, 0, 64, 64, &a));
  assert(!pne_pixels_tile_checksum(buf, 32, 64, 64, 0, 0, 64, 64, &a));
  return 0;
}
