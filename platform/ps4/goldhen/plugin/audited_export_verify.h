#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif

// Device-side verification of the audited packed export stage,
// pure C shared by main.c and host tests. The host packed loader
// (std::filesystem/STL, 147 MB in RAM) cannot run in the PRX, so
// the plugin streams the stage file in bounded 64 KiB chunks
// from its own thread started at plugin_load
// (pne_export_verify_stream) and verifies exact size + SHA-256
// against the audited pin (docs/DLSSNR_310_8_3_LAYOUT_AUDIT.md,
// mirrored in packed_model_loader.h). It is deliberately NOT
// driven by flip events: the v7-v13 placement streamed 1 MiB
// per flip only after the bubble gate was ready, so a title
// that never proves the bubble produced no export_verify klog
// line at all. Container identity only: this does not prove
// tensor semantics or authorize dispatch by itself; the
// neural/FG gate still needs every other input evidenced.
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

// DLSZIKA ceded pair staged by nr-stage-audited-export
// (separate from the packed stage above: export_verify
// missing names the packed file, never this pair). Exact
// size + SHA-256 pins from the evidenced manifest/weights;
// the pinned manifest is the 106-block / 157-tensor graph,
// so verifying its digest verifies that identity. This
// proves staged-file identity only -- dispatch stays gated
// on attrs/wiring/weight-order evidence.
#define PNE_DLSZIKA_BLOCKS 106u
#define PNE_DLSZIKA_TENSORS 157u
#define PNE_DLSZIKA_MANIFEST_BYTES 82095ull
#define PNE_DLSZIKA_MANIFEST_SHA256_HEX \
  "8a6db9b9565b0cd98447837f75bd074b8d428588340fdd2196ae2a6f730a9a64"
#define PNE_DLSZIKA_MANIFEST_PATH \
  "/data/GoldHEN/ps4_neural_engine_dlszika_manifest.json"
#define PNE_DLSZIKA_WEIGHTS_BYTES 147695410ull
#define PNE_DLSZIKA_WEIGHTS_SHA256_HEX \
  "836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4"
#define PNE_DLSZIKA_WEIGHTS_PATH \
  "/data/GoldHEN/ps4_neural_engine_dlszika_weights.bin"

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

static inline int pne_dlszika_manifest_verifier_init(
    PneExportVerifier* v) {
  return pne_export_verifier_init(v, PNE_DLSZIKA_MANIFEST_BYTES,
                                  PNE_DLSZIKA_MANIFEST_SHA256_HEX);
}

static inline int pne_dlszika_weights_verifier_init(
    PneExportVerifier* v) {
  return pne_export_verifier_init(v, PNE_DLSZIKA_WEIGHTS_BYTES,
                                  PNE_DLSZIKA_WEIGHTS_SHA256_HEX);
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

// Terminal verdict reason for one load. The export thread is
// the writer; the flip thread re-logs the stored reason (see
// main.c) because the thread's own once-per-load line is emitted
// before any klog capture starts -- the klog reader captures a
// live stream, not a replay, so a load-time line is never in a
// capture taken after load. Storing fed+reason in shared state
// is what makes the verdict observable at all.
typedef enum PneExportReason {
  PNE_EXPORT_REASON_NONE = 0,
  PNE_EXPORT_REASON_MISSING = 1,        // fopen failed: stage absent
  PNE_EXPORT_REASON_INIT_FAILED = 2,    // verifier init failed (pin)
  PNE_EXPORT_REASON_THREAD_FAILED = 3,  // scePthreadCreate failed
  PNE_EXPORT_REASON_ABORTED = 4,        // unload during streaming
  PNE_EXPORT_REASON_OVERLONG = 5,       // file longer than the pin
  PNE_EXPORT_REASON_READ_ERROR = 6,     // fread error / bad stream
  PNE_EXPORT_REASON_SHORT = 7,          // clean EOF before pin size
  PNE_EXPORT_REASON_DIGEST_MISMATCH = 8,  // exact size, wrong SHA-256
  PNE_EXPORT_REASON_VERIFIED = 9
} PneExportReason;

static inline const char* pne_export_reason_name(int reason) {
  switch (reason) {
    case PNE_EXPORT_REASON_NONE: return "none";
    case PNE_EXPORT_REASON_MISSING: return "missing";
    case PNE_EXPORT_REASON_INIT_FAILED: return "init_failed";
    case PNE_EXPORT_REASON_THREAD_FAILED: return "thread_failed";
    case PNE_EXPORT_REASON_ABORTED: return "aborted";
    case PNE_EXPORT_REASON_OVERLONG: return "overlong";
    case PNE_EXPORT_REASON_READ_ERROR: return "read_error";
    case PNE_EXPORT_REASON_SHORT: return "short";
    case PNE_EXPORT_REASON_DIGEST_MISMATCH: return "digest_mismatch";
    case PNE_EXPORT_REASON_VERIFIED: return "verified";
    default: return "unknown";
  }
}

// Bounded-chunk streaming driver shared by the device thread
// (main.c) and host tests: reads an open stage file in
// PNE_EXPORT_VERIFY_CHUNK_BYTES pieces and feeds the verifier.
// Peak RAM is one chunk plus the verifier state, independent
// of stage size -- the 147,683,778-byte stage is never held
// in memory. yield_fn (may be NULL) runs after each 256 KiB fed;
// returning 0 aborts the stream early (device unload path).
// verified is 1 only on clean EOF with exact size + digest
// match; overlong input, a read error, a short read that is
// neither EOF nor error, or an early abort all fail closed.
#define PNE_EXPORT_VERIFY_CHUNK_BYTES 65536u

typedef struct PneExportVerifyResult {
  int verified;
  uint64_t fed;
  int read_error;
  int overlong;
} PneExportVerifyResult;

static inline void pne_export_verify_stream(
    FILE* f, PneExportVerifier* v, uint8_t* chunk,
    uint64_t chunk_bytes, int (*yield_fn)(void*),
    void* yield_arg, PneExportVerifyResult* out) {
  out->verified = 0;
  out->fed = 0;
  out->read_error = 0;
  out->overlong = 0;
  if (!f || !v || !chunk || chunk_bytes == 0) {
    out->read_error = 1;
    return;
  }
  uint64_t since_yield = 0;
  for (;;) {
    const size_t got = fread(chunk, 1, (size_t)chunk_bytes, f);
    if (got > 0) {
      if (!pne_export_verifier_feed(v, chunk, (uint64_t)got)) {
        out->overlong = 1;
        out->fed = v->fed;
        return;
      }
      out->fed = v->fed;
      since_yield += (uint64_t)got;
      if (yield_fn && since_yield >= 256u * 1024u) {
        since_yield = 0;
        if (!yield_fn(yield_arg)) return;
      }
    }
    if (got < (size_t)chunk_bytes) {
      if (ferror(f) != 0)
        out->read_error = 1;
      else if (feof(f) != 0)
        out->verified = pne_export_verifier_finish(v);
      else
        out->read_error = 1;
      return;
    }
  }
}

// Classify a finished stream result into a terminal reason.
// Single source of truth shared by main.c and host tests: a
// truncated file is SHORT (clean EOF, fed < expected), an
// exact-size file with the wrong digest is DIGEST_MISMATCH
// (never "done" with verified=0 and no reason), and a null
// result is a read error. The abort-on-unload case is decided
// by the thread (g_running), not here.
static inline int pne_export_stream_reason(
    const PneExportVerifyResult* r, uint64_t expected_bytes) {
  if (!r) return PNE_EXPORT_REASON_READ_ERROR;
  if (r->overlong) return PNE_EXPORT_REASON_OVERLONG;
  if (r->read_error) return PNE_EXPORT_REASON_READ_ERROR;
  if (r->verified) return PNE_EXPORT_REASON_VERIFIED;
  if (r->fed < expected_bytes) return PNE_EXPORT_REASON_SHORT;
  return PNE_EXPORT_REASON_DIGEST_MISMATCH;
}

#ifdef __cplusplus
}
#endif
