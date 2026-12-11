#pragma once
#include <stdint.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif

// Device-side verification of the audited packed export stage,
// pure C shared by main.c and host tests. The host packed loader
// (std::filesystem/STL, 147 MB in RAM) cannot run in the PRX, so
// the plugin streams the stage file in bounded chunks across
// flip events and verifies exact size + SHA-256 against the
// audited pin (docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md, mirrored in
// packed_model_loader.h). Container identity only: this does
// not prove tensor semantics or authorize dispatch by itself;
// the neural/FG gate still needs every other input evidenced.
// The known models/test/weights.bin (147,695,410 bytes, resource
// hash) fails the exact-size check, as it must.
#define PNE_AUDITED_STAGE_BYTES 147683778ull
#define PNE_AUDITED_STAGE_SHA256_HEX \
  "37a293b5b781b9351a8b4b5fbeb2ff68fbd8a84891378950812ff3b99d161116"
// Fixed device location for the packed stage payload (raw stage
// bytes only, no manifest/header). Absent file = export stays
// unverified; nothing is downloaded or fabricated.
#define PNE_AUDITED_STAGE_PATH \
  "/data/GoldHEN/ps4_neural_engine_packed_stage.bin"

typedef struct PneSha256 {
  uint32_t state[8];
  uint64_t total;
  uint8_t block[64];
  uint32_t buffered;
} PneSha256;

static inline uint32_t pne_rotr32(uint32_t x, int n) {
  return (x >> n) | (x << (32 - n));
}

static inline void pne_sha256_block(PneSha256* ctx,
                                    const uint8_t* p) {
  static const uint32_t k[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,
    0x59f111f1u,0x923f82a4u,0xab1c5ed5u,0xd807aa98u,0x12835b01u,
    0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,
    0xc19bf174u,0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,
    0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,0x983e5152u,
    0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,
    0x06ca6351u,0x14292967u,0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,
    0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,
    0xd6990624u,0xf40e3585u,0x106aa070u,0x19a4c116u,0x1e376c08u,
    0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,
    0x682e6ff3u,0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,
    0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u};
  uint32_t w[64];
  for (int i = 0; i < 16; ++i)
    w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
           ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
  for (int i = 16; i < 64; ++i) {
    const uint32_t s0 = pne_rotr32(w[i - 15], 7) ^
                        pne_rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const uint32_t s1 = pne_rotr32(w[i - 2], 17) ^
                        pne_rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2],
           d = ctx->state[3], e = ctx->state[4], f = ctx->state[5],
           g = ctx->state[6], h = ctx->state[7];
  for (int i = 0; i < 64; ++i) {
    const uint32_t s1 = pne_rotr32(e, 6) ^ pne_rotr32(e, 11) ^
                        pne_rotr32(e, 25);
    const uint32_t ch = (e & f) ^ (~e & g);
    const uint32_t t1 = h + s1 + ch + k[i] + w[i];
    const uint32_t s0 = pne_rotr32(a, 2) ^ pne_rotr32(a, 13) ^
                        pne_rotr32(a, 22);
    const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const uint32_t t2 = s0 + maj;
    h = g; g = f; f = e; e = d + t1;
    d = c; c = b; b = a; a = t1 + t2;
  }
  ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c;
  ctx->state[3] += d; ctx->state[4] += e; ctx->state[5] += f;
  ctx->state[6] += g; ctx->state[7] += h;
}

static inline void pne_sha256_init(PneSha256* ctx) {
  static const uint32_t init[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  memcpy(ctx->state, init, sizeof(init));
  ctx->total = 0;
  ctx->buffered = 0;
}

static inline void pne_sha256_update(PneSha256* ctx,
                                     const uint8_t* data,
                                     uint64_t size) {
  ctx->total += size;
  while (size > 0) {
    const uint32_t room = 64 - ctx->buffered;
    const uint32_t take = size < room ? (uint32_t)size : room;
    memcpy(ctx->block + ctx->buffered, data, take);
    ctx->buffered += take;
    data += take;
    size -= take;
    if (ctx->buffered == 64) {
      pne_sha256_block(ctx, ctx->block);
      ctx->buffered = 0;
    }
  }
}

static inline void pne_sha256_final(PneSha256* ctx, uint8_t out[32]) {
  const uint64_t bits = ctx->total * 8;
  const uint8_t pad = 0x80;
  pne_sha256_update(ctx, &pad, 1);
  const uint8_t zero = 0;
  while (ctx->buffered != 56) pne_sha256_update(ctx, &zero, 1);
  uint8_t len[8];
  for (int i = 0; i < 8; ++i) len[i] = (uint8_t)(bits >> (56 - 8 * i));
  // Feed length without disturbing the byte count semantics:
  // buffered is 56, so these 8 bytes complete the final block.
  memcpy(ctx->block + 56, len, 8);
  pne_sha256_block(ctx, ctx->block);
  for (int i = 0; i < 8; ++i) {
    out[i * 4] = (uint8_t)(ctx->state[i] >> 24);
    out[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
    out[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
    out[i * 4 + 3] = (uint8_t)ctx->state[i];
  }
}

// Streaming exact-size + SHA-256 verifier. Feed returns 0 on
// overlong input (fail-closed, state poisoned); finish returns
// 1 only on exact size and digest match.
typedef struct PneExportVerifier {
  PneSha256 sha;
  uint64_t expected_bytes;
  uint64_t fed;
  uint8_t expected_digest[32];
  int poisoned;
} PneExportVerifier;

static inline int pne_hex_digest(const char* hex, uint8_t out[32]) {
  if (!hex || strlen(hex) != 64) return 0;
  for (int i = 0; i < 32; ++i) {
    int v[2];
    for (int j = 0; j < 2; ++j) {
      const char c = hex[i * 2 + j];
      if (c >= '0' && c <= '9') v[j] = c - '0';
      else if (c >= 'a' && c <= 'f') v[j] = c - 'a' + 10;
      else return 0;
    }
    out[i] = (uint8_t)(v[0] * 16 + v[1]);
  }
  return 1;
}

static inline int pne_export_verifier_init(PneExportVerifier* v,
                                           uint64_t expected_bytes,
                                           const char* expected_hex) {
  if (!v || expected_bytes == 0 ||
      !pne_hex_digest(expected_hex, v->expected_digest))
    return 0;
  pne_sha256_init(&v->sha);
  v->expected_bytes = expected_bytes;
  v->fed = 0;
  v->poisoned = 0;
  return 1;
}

static inline int pne_export_verifier_init_audited(
    PneExportVerifier* v) {
  return pne_export_verifier_init(v, PNE_AUDITED_STAGE_BYTES,
                                  PNE_AUDITED_STAGE_SHA256_HEX);
}

static inline int pne_export_verifier_feed(PneExportVerifier* v,
                                           const uint8_t* data,
                                           uint64_t size) {
  if (!v || v->poisoned || (!data && size > 0) ||
      size > v->expected_bytes - v->fed) {
    if (v) v->poisoned = 1;
    return 0;
  }
  pne_sha256_update(&v->sha, data, size);
  v->fed += size;
  return 1;
}

static inline int pne_export_verifier_finish(PneExportVerifier* v) {
  if (!v || v->poisoned || v->fed != v->expected_bytes) return 0;
  uint8_t digest[32];
  pne_sha256_final(&v->sha, digest);
  uint8_t diff = 0;
  for (int i = 0; i < 32; ++i) diff |= digest[i] ^ v->expected_digest[i];
  return diff == 0;
}

#ifdef __cplusplus
}
#endif
