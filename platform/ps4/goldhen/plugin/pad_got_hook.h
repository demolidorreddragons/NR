// GOT-slot pad hook: the safe suppression route.
//
// The 0.22 crash detoured the libScePad export thunks
// (jmp [rip+disp32]); the SDK detour copies that prologue
// into its stub without relocating the displacement, so
// HOOK_CONTINUE jumped wild (klog run 49192250179).
//
// Proven alternative, used by in-process agents: find the
// title's import (GOT) slots that hold the scePadRead /
// scePadReadState export addresses and atomically swap in
// the hook, saving the original value to call and to
// restore on menu close. No code is patched, no trampoline
// exists, removal is one atomic store per slot.
// Sources: docs/PAD_HOOK_METHOD.md (AstroBotVR2 GOT-by-NID
// from an external payload; aniketoshen kbm agent GOT-slot
// scan by value from inside the game process -- the route
// implemented here, since this plugin already runs inside
// the title and needs no ptrace/kernel dynlib object).
//
// 0.26 crash hardening: only RELRO import-table slots
// (segment prot == PROT_READ exactly) are candidates. RW
// segments, executable segments, libScePad/libkernel
// themselves and the exports' own FF 25 thunk slots are
// never patched; mprotect restores the segment's original
// prot, never a hardcoded PROT_READ. A cached slot is
// revalidated against the live module list (module +
// segment + prot) before it is dereferenced again.
//
// This header is the pure, host-tested part: segment scan
// for slots holding a target value plus the exclusion /
// prot predicates. Module enumeration, mprotect and the
// atomic swaps live in main.c.
#ifndef PNE_PAD_GOT_HOOK_H
#define PNE_PAD_GOT_HOOK_H

#include <stdbool.h>
#include <stdint.h>

// One loaded-module segment as reported by
// sceKernelGetModuleInfo (addr/size/prot; prot bits are
// PROT_READ=1, PROT_WRITE=2, PROT_EXEC=4 on Orbis).
typedef struct PneGotSegment {
  uintptr_t addr;
  uint32_t size;
  int32_t prot;
} PneGotSegment;

// Only a read-only (RELRO) segment is a patchable import
// table. RW data holding the export address is a function
// pointer variable, not a GOT slot; executable segments
// hold immediates. Both are refused.
static inline int pne_got_segment_patchable(int32_t prot) {
  return prot == 1;  // PROT_READ only
}

// Modules that must never be patched: the pad library
// itself (its internal slots are not the title's imports),
// libkernel, and our own PRX (matched by the caller via
// code address; name check here is defense in depth).
static inline int pne_got_module_excluded(const char *name) {
  if (!name) return 1;
  const char *needles[3] = {"libScePad", "libkernel",
                            "ps4_neural_engine"};
  for (int n = 0; n < 3; ++n) {
    const char *needle = needles[n];
    for (const char *p = name; *p; ++p) {
      const char *a = p;
      const char *b = needle;
      while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) break;
        ++a;
        ++b;
      }
      if (!*b) return 1;
    }
  }
  return 0;
}

// A slot inside [segment) with RELRO prot: cache
// revalidation before dereferencing a remembered slot.
static inline int pne_got_slot_in_segment(
    const PneGotSegment *segment, uintptr_t slot) {
  if (!segment || !pne_got_segment_patchable(segment->prot))
    return 0;
  return slot >= segment->addr &&
         slot + 8 <= segment->addr + segment->size &&
         (slot & 7u) == 0;
}

// Scan one segment for 8-byte slots holding `target`.
// Only RELRO (prot==1) segments are scanned. Appends slot
// addresses to out[0..cap), returns the total number of
// matches found (may exceed cap; caller fails closed
// instead of patching a subset it cannot restore).
static inline uint32_t pne_got_scan_segment(
    const PneGotSegment *segment, uintptr_t target,
    uintptr_t *out, uint32_t cap, uint32_t already) {
  if (!segment || !segment->addr || target == 0) return already;
  if (!pne_got_segment_patchable(segment->prot)) return already;
  const uintptr_t begin = (segment->addr + 7) & ~(uintptr_t)7;
  const uintptr_t end = segment->addr + segment->size;
  if (end < begin) return already;
  uint32_t found = already;
  for (uintptr_t p = begin; p + 8 <= end; p += 8) {
    if (*(const uintptr_t *)p == target) {
      if (out && found < cap) out[found] = p;
      ++found;
    }
  }
  return found;
}

#endif  // PNE_PAD_GOT_HOOK_H
