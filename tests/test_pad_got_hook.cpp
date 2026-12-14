// Host contract for the GOT-slot scan behind the
// menu-scoped pad hook (pad_got_hook.h): only
// non-executable segments are scanned, matches append
// across segments, and overflow is counted (caller fails
// closed) instead of silently truncated.
#include <cassert>
#include <cstdint>

#include "pad_got_hook.h"

int main() {
  alignas(8) static uintptr_t data[16];
  const uintptr_t target = 0x8004c60a0ull;
  for (int i = 0; i < 16; ++i) data[i] = 0x1000 + i;
  data[2] = target;
  data[9] = target;

  uintptr_t out[4] = {};
  // Only RELRO (prot==1) is patchable; RW is refused.
  PneGotSegment rw{(uintptr_t)data, sizeof(data), 1 | 2};
  assert(pne_got_scan_segment(&rw, target, out, 4, 0) == 0);
  assert(!pne_got_segment_patchable(1 | 2));
  assert(!pne_got_segment_patchable(1 | 4));
  assert(pne_got_segment_patchable(1));
  rw.prot = 1;
  uint32_t found = pne_got_scan_segment(&rw, target, out, 4, 0);
  assert(found == 2);
  assert(out[0] == (uintptr_t)&data[2]);
  assert(out[1] == (uintptr_t)&data[9]);

  // Executable segment: never scanned, even with matches.
  PneGotSegment rx{(uintptr_t)data, sizeof(data), 1 | 4};
  assert(pne_got_scan_segment(&rx, target, out, 4, 0) == 0);

  // Append across segments keeps earlier matches.
  found = pne_got_scan_segment(&rw, target, out, 4, found);
  assert(found == 4);
  assert(out[2] == (uintptr_t)&data[2]);

  // Overflow is counted beyond cap, not truncated away:
  // the caller must fail closed rather than patch a subset.
  found = pne_got_scan_segment(&rw, target, out, 4, found);
  assert(found == 6);

  // Null/zero inputs find nothing.
  assert(pne_got_scan_segment(nullptr, target, out, 4, 0) == 0);
  assert(pne_got_scan_segment(&rw, 0, out, 4, 0) == 0);
  PneGotSegment empty{0, 0, 1};
  assert(pne_got_scan_segment(&empty, target, out, 4, 0) == 0);
  // Module exclusion + cache slot revalidation predicates.
  assert(pne_got_module_excluded("libScePad.sprx"));
  assert(pne_got_module_excluded("libkernel.sprx"));
  assert(pne_got_module_excluded(nullptr));
  assert(!pne_got_module_excluded("eboot.bin"));
  PneGotSegment relro{(uintptr_t)data, sizeof(data), 1};
  assert(pne_got_slot_in_segment(&relro, (uintptr_t)&data[2]));
  assert(!pne_got_slot_in_segment(&relro, (uintptr_t)data - 8));
  relro.prot = 1 | 2;
  assert(!pne_got_slot_in_segment(&relro, (uintptr_t)&data[2]));
  return 0;
}
