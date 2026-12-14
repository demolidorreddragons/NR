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
// This header is the pure, host-tested part: segment scan
// for slots holding a target value. Module enumeration,
// mprotect and the atomic swaps live in main.c.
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

// Scan one segment for 8-byte slots holding `target`.
// Only non-executable segments are import tables; code
// segments are never scanned (a qword in .text that happens
// to equal the address is an immediate, not a slot).
// Appends slot addresses to out[0..cap), returns the total
// number of matches found (may exceed cap; caller fails
// closed instead of patching a subset it cannot restore).
static inline uint32_t pne_got_scan_segment(
    const PneGotSegment *segment, uintptr_t target,
    uintptr_t *out, uint32_t cap, uint32_t already) {
  if (!segment || !segment->addr || target == 0) return already;
  if (segment->prot & 4) return already;  // executable: skip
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
