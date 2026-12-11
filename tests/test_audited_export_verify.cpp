#include "audited_export_verify.h"
#include <cassert>
#include <cstring>
#include <string>
int main() {
  // SHA-256 known vectors, chunked feeding.
  PneExportVerifier v;
  assert(pne_export_verifier_init(
      &v, 3,
      "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  assert(pne_export_verifier_feed(&v, (const uint8_t*)"a", 1));
  assert(pne_export_verifier_feed(&v, (const uint8_t*)"bc", 2));
  assert(pne_export_verifier_finish(&v));
  // Empty-message digest via 1-byte expected mismatch paths.
  assert(pne_export_verifier_init(
      &v, 56,
      "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
  const char* msg =
      "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  for (int i = 0; i < 56; ++i)
    assert(pne_export_verifier_feed(
        &v, (const uint8_t*)msg + i, 1));
  assert(pne_export_verifier_finish(&v));
  // Short, overlong and wrong-digest all fail closed.
  assert(pne_export_verifier_init_audited(&v));
  assert(v.expected_bytes == 147683778ull);
  assert(!pne_export_verifier_finish(&v));
  assert(pne_export_verifier_init(&v, 3,
      "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  assert(!pne_export_verifier_feed(&v, (const uint8_t*)"abcd", 4));
  assert(!pne_export_verifier_finish(&v));
  assert(pne_export_verifier_init(&v, 3,
      "0000000000000000000000000000000000000000000000000000000000000000"));
  assert(pne_export_verifier_feed(&v, (const uint8_t*)"abc", 3));
  assert(!pne_export_verifier_finish(&v));
  assert(!pne_export_verifier_init(&v, 0,
      "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  assert(!pne_export_verifier_init(&v, 3, "xyz"));
  assert(!pne_export_verifier_feed(nullptr, (const uint8_t*)"a", 1));
  return 0;
}
