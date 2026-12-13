#ifndef PNE_FNV1A64_H
#define PNE_FNV1A64_H
/* Single FNV-1a 64 fingerprint shared by the installer marker,
   the menu config save log and the plugin config read log, so
   the three proofs can never drift apart. Not cryptographic:
   it detects torn/corrupted copies and proves the plugin read
   exactly the bytes the menu wrote (compare fnv= values).
   Offset basis 14695981039346656037 (0xcbf29ce484222325) and
   prime 1099511628211 (0x100000001b3) are the published FNV
   constants; host vectors in tests/test_menu_input.cpp pin
   them ("" -> offset, "a" -> 0xaf63dc4c8601ec8c,
   "foobar" -> 0x85944171f73967e8). The pre-018 code used a
   truncated offset (1469598103934665603), so old marker/config
   fingerprints intentionally stop matching: the first 018
   launch reinstalls once and rewrites the marker. */
#include <stddef.h>
#include <stdint.h>

#define PNE_FNV1A64_OFFSET 14695981039346656037ULL
#define PNE_FNV1A64_PRIME 1099511628211ULL

static inline uint64_t pne_fnv1a64_update(uint64_t hash,
                                          const void* data,
                                          size_t length) {
    const unsigned char* bytes = (const unsigned char*)data;
    for (size_t i = 0; i < length; ++i) {
        hash ^= bytes[i];
        hash *= PNE_FNV1A64_PRIME;
    }
    return hash;
}

static inline uint64_t pne_fnv1a64(const void* data, size_t length) {
    return pne_fnv1a64_update(PNE_FNV1A64_OFFSET, data, length);
}
#endif
