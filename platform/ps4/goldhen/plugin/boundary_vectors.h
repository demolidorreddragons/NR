#pragma once
#include <stdint.h>
#include <string.h>
#include "audited_export_verify.h"
#include "neural_fg_proofs.h"
#ifdef __cplusplus
extern "C" {
#endif
// Boundary-vector evidence ingestion for block_upsample
// semantics. Real vectors do not exist in this repo and must
// never be invented here: they are produced on the owner's PC
// from the ceded model, dropped at PNE_BOUNDARY_VECTORS_PATH,
// and become proof only when (a) the file is structurally
// exact, (b) it names the audited export SHA-256, (c) its own
// SHA-256 equals the pin compiled below, and (d) the computed
// max |expected-candidate| over every sample is within the
// file's declared tolerance. The pin is all-zero today, so a
// dropped file logs its SHA-256 (boundary_vectors line) for
// pinning in the next build and still reports
// boundary_vectors_unpinned -- ingestion ready, proof absent,
// nothing relaxed.
//
// Format (little-endian, exact, no trailing bytes):
//   char[8] "PNEBV001"; u32 version=1; u32 record_count=4;
//   u32 tolerance_milli (>0); u8[32] export_sha256;
//   per record: u32 block_id, in_c, out_c, in_h, in_w,
//     out_h, out_w, layout (0=NCHW,1=NHWC),
//     dtype (0=fp32,1=fp16,2=e4m3), sample_count;
//     then sample_count pairs of i32 expected_milli,
//     candidate_milli (values scaled x1000).
// Records must be exactly the manifest transition blocks
// 48/56/62/66 with evidenced channels in=2c, out=c
// (c=256/128/64/32); spatial dims are whatever the real
// vectors declare (none are evidenced in-repo, so none are
// asserted here beyond nonzero/bounded).
#define PNE_BOUNDARY_VECTORS_PATH \
  "/data/GoldHEN/ps4_neural_engine_boundary_vectors.bin"
#define PNE_BOUNDARY_VECTORS_MAX_BYTES (4u * 1024u * 1024u)
#define PNE_BOUNDARY_MIN_SAMPLES 16u
#define PNE_BOUNDARY_MAX_SAMPLES 65536u
// Pin of the real boundary-vector file. All-zero = unpinned:
// no file can close semantics until the real file's SHA-256
// (logged on device) is compiled in here.
static const uint8_t PNE_BOUNDARY_VECTORS_PIN[32] = {0};

typedef struct PneBoundaryVectorsResult {
  const char* blocker;
  uint32_t blocks;
  uint32_t min_samples;
  uint32_t max_abs_err_milli;
  uint32_t tolerance_milli;
  uint8_t file_sha256[32];
} PneBoundaryVectorsResult;

static inline uint32_t pne_bv_u32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline int pne_bv_hexval(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}
// Audited export SHA-256 as bytes, from the single hex pin.
static inline int pne_bv_export_sha(uint8_t out[32]) {
  const char* hex = PNE_AUDITED_STAGE_SHA256_HEX;
  for (int i = 0; i < 32; ++i) {
    const int hi = pne_bv_hexval(hex[2 * i]);
    const int lo = pne_bv_hexval(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return 0;
    out[i] = (uint8_t)((hi << 4) | lo);
  }
  return 1;
}
static inline uint32_t pne_bv_channels(uint32_t block) {
  switch (block) {
    case 48: return 256;
    case 56: return 128;
    case 62: return 64;
    case 66: return 32;
    default: return 0;
  }
}
// expected_pin: 32 bytes, all-zero means unpinned.
static inline PneBoundaryVectorsResult pne_boundary_vectors_parse(
    const uint8_t* data, uint32_t size,
    const uint8_t expected_pin[32]) {
  PneBoundaryVectorsResult r;
  memset(&r, 0, sizeof(r));
  r.blocker = "boundary_vectors_missing";
  if (!data || size == 0) return r;
  PneSha256 sha;
  pne_sha256_init(&sha);
  pne_sha256_update(&sha, data, size);
  pne_sha256_final(&sha, r.file_sha256);
  r.blocker = "boundary_vectors_malformed";
  if (size > PNE_BOUNDARY_VECTORS_MAX_BYTES || size < 52u)
    return r;
  if (memcmp(data, "PNEBV001", 8) != 0) return r;
  if (pne_bv_u32(data + 8) != 1u) return r;
  if (pne_bv_u32(data + 12) != 4u) return r;
  r.tolerance_milli = pne_bv_u32(data + 16);
  if (r.tolerance_milli == 0) return r;
  uint8_t export_sha[32];
  if (!pne_bv_export_sha(export_sha) ||
      memcmp(data + 20, export_sha, 32) != 0) {
    r.blocker = "boundary_vectors_export_mismatch";
    return r;
  }
  uint32_t off = 52;
  uint32_t seen_mask = 0;
  r.min_samples = 0xffffffffu;
  for (int rec = 0; rec < 4; ++rec) {
    if (off > size || size - off < 40u) return r;
    const uint32_t block = pne_bv_u32(data + off);
    const uint32_t in_c = pne_bv_u32(data + off + 4);
    const uint32_t out_c = pne_bv_u32(data + off + 8);
    const uint32_t in_h = pne_bv_u32(data + off + 12);
    const uint32_t in_w = pne_bv_u32(data + off + 16);
    const uint32_t out_h = pne_bv_u32(data + off + 20);
    const uint32_t out_w = pne_bv_u32(data + off + 24);
    const uint32_t layout = pne_bv_u32(data + off + 28);
    const uint32_t dtype = pne_bv_u32(data + off + 32);
    const uint32_t samples = pne_bv_u32(data + off + 36);
    off += 40;
    const uint32_t c = pne_bv_channels(block);
    const uint32_t bit = block == 48 ? 1u : block == 56 ? 2u
                         : block == 62 ? 4u : block == 66 ? 8u : 0u;
    if (!c || !bit || (seen_mask & bit)) return r;
    if (in_c != 2u * c || out_c != c) return r;
    if (!in_h || !in_w || !out_h || !out_w || in_h > 4096u ||
        in_w > 4096u || out_h > 4096u || out_w > 4096u)
      return r;
    if (layout > 1u || dtype > 2u) return r;
    if (samples < PNE_BOUNDARY_MIN_SAMPLES ||
        samples > PNE_BOUNDARY_MAX_SAMPLES)
      return r;
    if (size - off < samples * 8u) return r;
    for (uint32_t i = 0; i < samples; ++i) {
      const int32_t expected =
          (int32_t)pne_bv_u32(data + off + i * 8u);
      const int32_t candidate =
          (int32_t)pne_bv_u32(data + off + i * 8u + 4u);
      int64_t diff = (int64_t)expected - (int64_t)candidate;
      if (diff < 0) diff = -diff;
      if (diff > (int64_t)r.max_abs_err_milli)
        r.max_abs_err_milli =
            diff > 0xffffffffll ? 0xffffffffu : (uint32_t)diff;
    }
    off += samples * 8u;
    seen_mask |= bit;
    if (samples < r.min_samples) r.min_samples = samples;
    r.blocks++;
  }
  if (off != size || seen_mask != 0xfu) return r;
  int pin_zero = 1;
  if (expected_pin)
    for (int i = 0; i < 32; ++i)
      if (expected_pin[i]) pin_zero = 0;
  if (!expected_pin || pin_zero) {
    r.blocker = "boundary_vectors_unpinned";
    return r;
  }
  if (memcmp(r.file_sha256, expected_pin, 32) != 0) {
    r.blocker = "boundary_vectors_pin_mismatch";
    return r;
  }
  if (r.max_abs_err_milli > r.tolerance_milli) {
    r.blocker = "boundary_vector_error";
    return r;
  }
  r.blocker = "none";
  return r;
}
// Feed the v9 semantics proof: pinned only on exact pin match
// with error inside tolerance (blocker "none").
static inline PneSemanticsProofInput pne_boundary_vectors_proof(
    const PneBoundaryVectorsResult* r, int export_verified) {
  PneSemanticsProofInput s;
  s.transition_blocks_with_vectors = r ? r->blocks : 0;
  s.samples_per_block = r && r->blocks ? r->min_samples : 0;
  s.max_abs_err_milli = r ? r->max_abs_err_milli : 0;
  s.tolerance_milli = r ? r->tolerance_milli : 0;
  s.export_verified = export_verified;
  s.evidence_pinned =
      r && r->blocker[0] == 'n' && r->blocker[1] == 'o' &&
      r->blocker[2] == 'n' && r->blocker[3] == 'e';
  return s;
}
#ifdef __cplusplus
}
#endif
