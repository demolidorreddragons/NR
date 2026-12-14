# DLSZIKA experimental 0.26 — Up+X freeze crash fix

Device root cause (0.25, Deniz 2026-12-14): freeze exactly at
Up+X in God of War Ragnarök gameplay, black screen,
CE-34878-0. The toggle edge armed the first real compute DCB
submit plus `sceGnmSubmitDone` sync on the game thread, the
display-enhance opt-in was hardcoded on, the flip thread could
block on the cache lock behind a cold prebuild, the first menu
blit was an uncapped whole-panel RMW decided before the bubble,
layout scoring ran under the state lock every session, and the
pad GOT hook restored a hardcoded prot and dereferenced cached
slots without revalidation.

0.26 fixes (fail-closed; the plugin must never take the game
down):

- GPU: Up+X arms the fence probe only. Enhance self-test and
  display dispatch run only behind the exact-token opt-in file
  (`PNE_GPU_DISPLAY_ENHANCE_V1`, default absent/off), read on
  the input thread. `sceGnmSubmitDone` is never called from the
  hook; the fence label is the completion proof. Pre-submit
  evidence goes through the hook log ring.
- Cache lock: flip thread try-locks; a cold prebuild skips the
  frame as `cache_busy` instead of blocking the flip.
- Menu blit: deadline re-decided after the bubble with real
  post-bubble time; no CPU menu in the first session while
  uncalibrated (bubble only); later, one band slice capped at
  131072 px calibrates the model; whole menu only with a
  calibrated estimate inside budget+deadline; blown-budget
  latch is not reset while uncalibrated.
- Layout: locked layout survives sessions (same surface);
  scoring runs with no lock held; session epoch revalidated
  before applying scores/marks/latches; reset clears cache
  globals inside the cache lock.
- Pad GOT: only RELRO (prot==1) slots; libScePad/libkernel/
  own PRX and the exports' FF 25 thunk slots excluded;
  mprotect restores the original prot; module+slot logged;
  cached slots revalidated against the live module list
  before dereference; rollback includes the failed slot;
  state cleared only when restored == count.
- Robustness: equeue drain aborts on flip-record pop failure
  (no draw from an invalid record, pairing resynced); hook
  log ring drain capped at 32 lines; unload joins all threads
  before removing hooks (shutdown flag refuses new work);
  pending clamped >= 0; per_game_count clamped.

Not proven on console until Deniz's screen test: Up+X opens
without freeze, bubble visible/stable, menu complete from the
second session (first session bubble-only while uncalibrated),
game not slowed, Exit restores input, no CE-34878-0.
