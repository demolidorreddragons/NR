# PM4 direct (candidate, gated, no submit)

Deniz approved adapting direct-PM4 GPU ideas (Garlic LLM
class) into NR on 2026-12-12: build compute command packets
ourselves instead of depending only on
`sceGnmDispatchDirect`, whose footprint is still unproven
on device (9/12/13 dwords, see `gpu_enhance_encode.h`).

## What exists now

- `platform/ps4/goldhen/plugin/pm4_direct.h`: candidate
  encoder + validator shared by plugin `main.c` and host
  tests. Builds SET_SH_REG (PGM_LO/HI, RSRC1/2,
  NUM_THREAD_X/Y/Z, caller user-data packet),
  DISPATCH_DIRECT and the proven EVENT_WRITE_EOP fence.
- Validator is fail-closed: only NOP / SET_SH_REG /
  DISPATCH_DIRECT / EVENT_WRITE_EOP, exact packet extents,
  SH offsets inside the compute window, dispatch before
  fence, nothing after the fence, no trailing dwords.
- Gate: building/logging a candidate requires opt-in +
  fence proven. `pne_pm4_may_submit` always returns 0.
- Device log: `component_status ... pm4=encoder_validator_gated_submit_off`
  at load, and `pm4_direct candidate_dwords=... valid=...
  packets=... submit=0` beside `gpu_enhance_encode_probe`,
  built in scratch memory only, never submitted.
- Host proof: `tests/test_pm4_direct.cpp` (packet shapes,
  register offsets, corruption rejection, gate).

## Evidence and limits

SET_SH_REG/EOP encodings and COMPUTE_USER_DATA_2 offset are
already evidenced in this repo; register offsets follow
the GFX8 SH map anchored by COMPUTE_PGM_RSRC2=0xB84C,
COMPUTE_TMPRING_SIZE=0xB860, COMPUTE_USER_DATA_0=0xB900.
DISPATCH_DIRECT opcode/initiator and NUM_THREAD semantics
are candidate values, NOT device-proven. This path serves
shader/DLSZIKA/FG dispatch later only after: (1) dword
comparison against driver encoder output on device,
(2) fence-proven scratch submit on our own surface,
(3) self-test mismatches=0. Until then dispatch stays off
and nothing here is presented as working on the PS4.
