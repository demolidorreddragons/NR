#include "audited_export_verify.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <random>
#include <string>

namespace fs = std::filesystem;

// CHECK() vanishes under NDEBUG, so a Release build would run
// an empty test and "pass". CHECK always evaluates and fails
// the process on violation.
#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,     \
                   #cond);                                              \
      return 1;                                                         \
    }                                                                   \
  } while (0)

// Deterministic synthetic stage bytes: byte(off) =
// ((off * 31) + 7) & 0xff. This is NOT model data and NOT the
// audited export: it only proves the streaming verifier
// handles a file of exactly the audited stage size
// (147,683,778 bytes) in bounded chunks. Its SHA-256 was
// computed independently with Python hashlib:
//   0c886f372e0fefe31e5e571f4cd90a4f7bf64afddf14e21dedd49a1a352953d5
static const char* kSyntheticStageSha256 =
    "0c886f372e0fefe31e5e571f4cd90a4f7bf64afddf14e21dedd49a1a352953d5";
static const uint64_t kSyntheticStageBytes = 147683778ull;

// Per-process unique temp directory. The previous fixed paths
// (/tmp/pne_export_verify_stage.bin etc.) collided between
// concurrent instances of this test: one instance could remove
// or truncate the 147 MB fixture while another was streaming
// it, failing the run intermittently. create_directory() is
// exclusive, so a name that already exists is never reused;
// the destructor removes the directory even on a CHECK exit.
struct UniqueTempDir {
  fs::path path;
  ~UniqueTempDir() {
    if (!path.empty()) {
      std::error_code ec;
      fs::remove_all(path, ec);
    }
  }
};

static bool make_unique_temp_dir(UniqueTempDir* out) {
  std::random_device rd;
  for (int attempt = 0; attempt < 100; ++attempt) {
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path candidate =
        fs::temp_directory_path() /
        ("pne_export_verify_test_" + std::to_string(stamp) + "_" +
         std::to_string(rd()) + "_" + std::to_string(attempt));
    std::error_code ec;
    if (fs::create_directory(candidate, ec)) {
      out->path = candidate;
      return true;
    }
  }
  return false;
}

static void fill_synthetic(uint8_t* buf, uint64_t off, size_t n) {
  for (size_t i = 0; i < n; ++i)
    buf[i] = (uint8_t)(((off + i) * 31 + 7) & 0xff);
}

static int g_yield_calls = 0;
static int count_yield(void*) {
  ++g_yield_calls;
  return 1;
}

static int abort_yield(void*) { return 0; }

// Peak RSS (KiB) from /proc/self/status; -1 when unavailable.
static long peak_rss_kib() {
  FILE* f = fopen("/proc/self/status", "r");
  if (!f) return -1;
  char line[256];
  long v = -1;
  while (fgets(line, sizeof(line), f)) {
    if (sscanf(line, "VmHWM: %ld kB", &v) == 1) break;
  }
  fclose(f);
  return v;
}

int main() {
  // SHA-256 known vectors, chunked feeding.
  PneExportVerifier v;
  CHECK(pne_export_verifier_init(
      &v, 3,
      "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  CHECK(pne_export_verifier_feed(&v, (const uint8_t*)"a", 1));
  CHECK(pne_export_verifier_feed(&v, (const uint8_t*)"bc", 2));
  CHECK(pne_export_verifier_finish(&v));
  // Empty-message digest via 1-byte expected mismatch paths.
  CHECK(pne_export_verifier_init(
      &v, 56,
      "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
  const char* msg =
      "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  for (int i = 0; i < 56; ++i)
    CHECK(pne_export_verifier_feed(
        &v, (const uint8_t*)msg + i, 1));
  CHECK(pne_export_verifier_finish(&v));
  // Padding-boundary vectors (message 'a'+(i%26)); digests
  // cross-checked against Python hashlib. These pin the
  // final() padding path for lengths straddling the 56/64
  // block boundary, which the 3- and 56-byte vectors miss.
  static const struct {
    int len;
    const char* hex;
  } kBoundary[] = {
      {55, "595615dbe4f0f407ae397d08b4c2cb870cb9b0e11937416f950c5160acf9c005"},
      {56, "784f623b787495078e93ff28a25b581df0584055a7e71d8cd90c454716b92f51"},
      {57, "808f0738aa4401bdee842e5a15a7baad5809f976d8eb6f9bd2683cebd2e8d671"},
      {63, "5ca3e1ef5207490eac01a795e5cc94d59582a5118bf9534665c8668d87aa647c"},
      {64, "2fcd5a0d60e4c941381fcc4e00a4bf8be422c3ddfafb93c809e8d1e2bfffae8e"},
      {65, "1b3cd1877ab2f2f19f7be001722554f336cb799df0329de0bb4c118dc6abc06d"},
      {119, "faef67da856d6fd9c8d12f9ed0a4fefd3cf0ce085ab43e2907418d457e3c354b"},
      {120, "c9512b08619c19fbb503c7da6b46ef20301e5f7a7a5f43989182398536f5c5c8"},
  };
  for (const auto& tc : kBoundary) {
    uint8_t buf[120];
    for (int i = 0; i < tc.len; ++i) buf[i] = (uint8_t)('a' + (i % 26));
    CHECK(pne_export_verifier_init(&v, (uint64_t)tc.len, tc.hex));
    int off = 0;
    while (off < tc.len) {
      const int n = tc.len - off > 7 ? 7 : tc.len - off;
      CHECK(pne_export_verifier_feed(&v, buf + off, (uint64_t)n));
      off += n;
    }
    CHECK(pne_export_verifier_finish(&v));
  }
  // DLSZIKA staged pair pins: 106-block manifest + weights,
  // separate from the packed stage.
  CHECK(PNE_DLSZIKA_BLOCKS == 106u);
  CHECK(PNE_DLSZIKA_TENSORS == 157u);
  CHECK(pne_dlszika_manifest_verifier_init(&v));
  CHECK(v.expected_bytes == 82095ull);
  CHECK(pne_dlszika_weights_verifier_init(&v));
  CHECK(v.expected_bytes == 147695410ull);
  CHECK(std::strcmp(PNE_DLSZIKA_MANIFEST_PATH,
      "/data/GoldHEN/ps4_neural_engine_dlszika_manifest.json") == 0);
  CHECK(std::strcmp(PNE_DLSZIKA_WEIGHTS_PATH,
      "/data/GoldHEN/ps4_neural_engine_dlszika_weights.bin") == 0);
  // Short, overlong and wrong-digest all fail closed.
  CHECK(pne_export_verifier_init_audited(&v));
  CHECK(v.expected_bytes == 147683778ull);
  CHECK(!pne_export_verifier_finish(&v));
  CHECK(pne_export_verifier_init(&v, 3,
      "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  CHECK(!pne_export_verifier_feed(&v, (const uint8_t*)"abcd", 4));
  CHECK(!pne_export_verifier_finish(&v));
  CHECK(pne_export_verifier_init(&v, 3,
      "0000000000000000000000000000000000000000000000000000000000000000"));
  CHECK(pne_export_verifier_feed(&v, (const uint8_t*)"abc", 3));
  CHECK(!pne_export_verifier_finish(&v));
  CHECK(!pne_export_verifier_init(&v, 0,
      "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  CHECK(!pne_export_verifier_init(&v, 3, "xyz"));
  CHECK(!pne_export_verifier_feed(nullptr, (const uint8_t*)"a", 1));

  // --- Full-size streaming: synthetic file of exactly the
  // audited stage size, verified with the same driver the
  // device thread uses (64 KiB chunks, 1 MiB yield cadence).
  // The file is generated in chunks and streamed back in
  // chunks; it is never held in RAM. No real weights are
  // involved: the bytes are a deterministic pattern and the
  // expected digest is the hashlib digest of that pattern.
  UniqueTempDir temp_dir;
  CHECK(make_unique_temp_dir(&temp_dir));
  {
    // Regression: two live instances must never share a path.
    UniqueTempDir other_dir;
    CHECK(make_unique_temp_dir(&other_dir));
    CHECK(other_dir.path != temp_dir.path);
    CHECK(fs::is_directory(other_dir.path));
  }
  const fs::path tmp = temp_dir.path / "stage.bin";
  static uint8_t chunk[1024 * 1024];
  {
    FILE* f = fopen(tmp.string().c_str(), "wb");
    CHECK(f);
    uint64_t off = 0;
    while (off < kSyntheticStageBytes) {
      const size_t n = kSyntheticStageBytes - off > sizeof(chunk)
                           ? sizeof(chunk)
                           : (size_t)(kSyntheticStageBytes - off);
      fill_synthetic(chunk, off, n);
      CHECK(fwrite(chunk, 1, n, f) == n);
      off += n;
    }
    CHECK(fclose(f) == 0);
    CHECK(fs::file_size(tmp) == kSyntheticStageBytes);
  }
  {
    FILE* f = fopen(tmp.string().c_str(), "rb");
    CHECK(f);
    CHECK(pne_export_verifier_init(&v, kSyntheticStageBytes,
                                    kSyntheticStageSha256));
    static uint8_t small[PNE_EXPORT_VERIFY_CHUNK_BYTES];
    PneExportVerifyResult r;
    g_yield_calls = 0;
    pne_export_verify_stream(f, &v, small, sizeof(small),
                             count_yield, nullptr, &r);
    CHECK(fclose(f) == 0);
    CHECK(r.verified);
    CHECK(!r.read_error && !r.overlong);
    CHECK(r.fed == kSyntheticStageBytes);
    // One yield per full MiB fed: 147683778 / 1048576 = 140.
    CHECK(g_yield_calls == 140);
    // Peak RSS must stay far below the 147 MB stage: the
    // stream holds one 64 KiB chunk, never the whole file.
    const long peak = peak_rss_kib();
    CHECK(peak < 0 || peak < 64 * 1024);
  }
  // Early-abort yield fails closed with a partial feed.
  {
    FILE* f = fopen(tmp.string().c_str(), "rb");
    CHECK(f);
    CHECK(pne_export_verifier_init(&v, kSyntheticStageBytes,
                                    kSyntheticStageSha256));
    static uint8_t small[PNE_EXPORT_VERIFY_CHUNK_BYTES];
    PneExportVerifyResult r;
    pne_export_verify_stream(f, &v, small, sizeof(small),
                             abort_yield, nullptr, &r);
    CHECK(fclose(f) == 0);
    CHECK(!r.verified);
    CHECK(r.fed == 1024u * 1024u);
    CHECK(!r.read_error && !r.overlong);
  }
  // Wrong digest on a full-size stream fails closed.
  {
    FILE* f = fopen(tmp.string().c_str(), "rb");
    CHECK(f);
    CHECK(pne_export_verifier_init(
        &v, kSyntheticStageBytes,
        "0000000000000000000000000000000000000000000000000000000000000000"));
    static uint8_t small[PNE_EXPORT_VERIFY_CHUNK_BYTES];
    PneExportVerifyResult r;
    pne_export_verify_stream(f, &v, small, sizeof(small), nullptr,
                             nullptr, &r);
    CHECK(fclose(f) == 0);
    CHECK(!r.verified && r.fed == kSyntheticStageBytes);
    CHECK(!r.read_error && !r.overlong);
  }
  // Truncated stream (short file) and overlong stream fail
  // closed through the same driver.
  {
    const fs::path short_path = temp_dir.path / "short.bin";
    FILE* w = fopen(short_path.string().c_str(), "wb");
    CHECK(w);
    CHECK(fwrite("abc", 1, 3, w) == 3);
    CHECK(fclose(w) == 0);
    FILE* f = fopen(short_path.string().c_str(), "rb");
    CHECK(f);
    CHECK(pne_export_verifier_init(
        &v, 10,
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    static uint8_t small[PNE_EXPORT_VERIFY_CHUNK_BYTES];
    PneExportVerifyResult r;
    pne_export_verify_stream(f, &v, small, sizeof(small), nullptr,
                             nullptr, &r);
    CHECK(fclose(f) == 0);
    CHECK(!r.verified && r.fed == 3);
    CHECK(!r.read_error && !r.overlong);
    fs::remove(short_path);
  }
  {
    const fs::path long_path = temp_dir.path / "long.bin";
    FILE* w = fopen(long_path.string().c_str(), "wb");
    CHECK(w);
    CHECK(fwrite("abcd", 1, 4, w) == 4);
    CHECK(fclose(w) == 0);
    FILE* f = fopen(long_path.string().c_str(), "rb");
    CHECK(f);
    CHECK(pne_export_verifier_init(
        &v, 3,
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    static uint8_t small[PNE_EXPORT_VERIFY_CHUNK_BYTES];
    PneExportVerifyResult r;
    pne_export_verify_stream(f, &v, small, sizeof(small), nullptr,
                             nullptr, &r);
    CHECK(fclose(f) == 0);
    // The oversized chunk is rejected atomically by feed, so
    // fed stays 0: nothing past the expected size is hashed.
    CHECK(!r.verified && r.overlong && r.fed == 0);
    CHECK(!r.read_error);
    fs::remove(long_path);
  }
  {
    PneExportVerifyResult r;
    static uint8_t small[PNE_EXPORT_VERIFY_CHUNK_BYTES];
    pne_export_verify_stream(nullptr, &v, small, sizeof(small),
                             nullptr, nullptr, &r);
    CHECK(!r.verified && r.read_error);
  }
  // Terminal-reason classification (shared with main.c):
  // verified / overlong / read-error / short (clean EOF below
  // the pin size) / digest-mismatch (exact size, wrong hash)
  // are distinct; "done verified=0" must never hide which one.
  {
    PneExportVerifyResult r{};
    r.verified = 1;
    r.fed = kSyntheticStageBytes;
    CHECK(pne_export_stream_reason(&r, kSyntheticStageBytes) ==
          PNE_EXPORT_REASON_VERIFIED);
    r.verified = 0;
    r.overlong = 1;
    r.fed = 0;
    CHECK(pne_export_stream_reason(&r, kSyntheticStageBytes) ==
          PNE_EXPORT_REASON_OVERLONG);
    r.overlong = 0;
    r.read_error = 1;
    CHECK(pne_export_stream_reason(&r, kSyntheticStageBytes) ==
          PNE_EXPORT_REASON_READ_ERROR);
    r.read_error = 0;
    r.fed = 3;
    CHECK(pne_export_stream_reason(&r, kSyntheticStageBytes) ==
          PNE_EXPORT_REASON_SHORT);
    r.fed = kSyntheticStageBytes;
    CHECK(pne_export_stream_reason(&r, kSyntheticStageBytes) ==
          PNE_EXPORT_REASON_DIGEST_MISMATCH);
    CHECK(pne_export_stream_reason(nullptr, kSyntheticStageBytes) ==
          PNE_EXPORT_REASON_READ_ERROR);
    CHECK(std::strcmp(pne_export_reason_name(
              PNE_EXPORT_REASON_VERIFIED), "verified") == 0);
    CHECK(std::strcmp(pne_export_reason_name(
              PNE_EXPORT_REASON_MISSING), "missing") == 0);
    CHECK(std::strcmp(pne_export_reason_name(
              PNE_EXPORT_REASON_THREAD_FAILED), "thread_failed") == 0);
    CHECK(std::strcmp(pne_export_reason_name(999), "unknown") == 0);
  }
  fs::remove(tmp);
  return 0;
}
