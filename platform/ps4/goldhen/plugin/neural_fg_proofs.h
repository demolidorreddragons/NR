#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// Device-evidence proofs for the three dispatch blockers that
// v8 hardcoded to 0. Each proof closes ONLY from measured
// evidence; missing/contradictory evidence stays fail-closed
// with a named sub-blocker. Nothing here fabricates proof:
// - descriptor: exact pass of the own-surface image_enhance
//   self-test (submit/done 0, fence label, all 4096 pixels
//   bit-exact vs CPU reference, descriptor table < 4 GiB).
//   That is the same V#/user-data ABI the neural chain uses.
// - semantics: numeric boundary vectors for all 4 manifest
//   transition blocks (48/56/62/66) within tolerance AND the
//   audited export verified. No vectors exist yet, so this
//   correctly reports boundary_vectors_missing today; it
//   closes the day real vectors are fed in, with no code
//   change and no relaxed tolerance.
// - own_flip: an actually executed own flip presenting a
//   distinct generated buffer at the midpoint, with plain-
//   flip fallback observed, same generation. Not executed
//   yet (pacing unproven; flipping the game's buffer blind
//   would flicker), so it reports own_flip_not_executed.
typedef struct PneDescriptorProofInput {
  int submit_result;
  int done_result;
  int fence_label_seen;
  uint32_t pixels_checked;
  uint32_t mismatches;
  uint64_t descriptor_table_addr;
} PneDescriptorProofInput;
// 0.26: sceGnmSubmitDone is never called from the hook
// (sync on the game thread froze Up+X); done_result stays
// NOT_RUN and the GPU-written fence label is the completion
// proof. A real done failure (other nonzero) still blocks.
#define PNE_DESCRIPTOR_DONE_NOT_RUN 0x7fffffff
static inline int pne_descriptor_qualified(
    const PneDescriptorProofInput* in) {
  return in && in->submit_result == 0 &&
         (in->done_result == 0 ||
          in->done_result == PNE_DESCRIPTOR_DONE_NOT_RUN) &&
         in->fence_label_seen && in->pixels_checked == 4096u &&
         in->mismatches == 0 && in->descriptor_table_addr != 0 &&
         in->descriptor_table_addr + 16u <= 0x100000000ull;
}
// Exact descriptor-proof failure for klog: qualified=0 alone
// did not say whether submit, fence, pixels or the table
// address blocked it. "none" == pne_descriptor_qualified.
static inline const char* pne_descriptor_proof_blocker(
    const PneDescriptorProofInput* in) {
  if (!in) return "descriptor_proof_input_missing";
  if (in->submit_result != 0) return "descriptor_submit_failed";
  if (in->done_result != 0 &&
      in->done_result != PNE_DESCRIPTOR_DONE_NOT_RUN)
    return "descriptor_submit_done_failed";
  if (!in->fence_label_seen) return "descriptor_fence_label_missing";
  if (in->pixels_checked != 4096u)
    return "descriptor_pixels_incomplete";
  if (in->mismatches != 0) return "descriptor_pixel_mismatches";
  if (in->descriptor_table_addr == 0 ||
      in->descriptor_table_addr + 16u > 0x100000000ull)
    return "descriptor_table_not_low";
  return "none";
}
typedef struct PneSemanticsProofInput {
  uint32_t transition_blocks_with_vectors;  // of 4: 48/56/62/66
  uint32_t samples_per_block;
  uint32_t max_abs_err_milli;
  uint32_t tolerance_milli;
  int export_verified;
  // Exact SHA-256 pin match of the real vector file
  // (boundary_vectors.h); unpinned evidence never closes.
  int evidence_pinned;
} PneSemanticsProofInput;
static inline const char* pne_semantics_proof_blocker(
    const PneSemanticsProofInput* in) {
  if (!in || in->transition_blocks_with_vectors < 4u ||
      in->samples_per_block == 0)
    return "boundary_vectors_missing";
  if (!in->export_verified) return "export_unverified";
  if (!in->evidence_pinned)
    return "boundary_vectors_unpinned";
  if (in->tolerance_milli == 0 ||
      in->max_abs_err_milli > in->tolerance_milli)
    return "boundary_vector_error";
  return "none";
}
static inline int pne_semantics_complete(
    const PneSemanticsProofInput* in) {
  const char* b = pne_semantics_proof_blocker(in);
  return b[0] == 'n' && b[1] == 'o' && b[2] == 'n' && b[3] == 'e';
}
typedef struct PneOwnFlipProofInput {
  int executed;
  int flip_result;
  int32_t generated_index;
  int32_t previous_index;
  int32_t current_index;
  uint32_t registered_count;
  uint64_t generation;
  uint64_t proof_generation;
  uint64_t previous_present_us;
  uint64_t generated_present_us;
  uint64_t current_present_us;
  uint64_t midpoint_tolerance_us;
  int fallback_observed;
  // Game registration range the proof was assembled against.
  // The generated index is only distinct when it is exactly
  // game_start + game_num (the qualified surface index); a
  // bare generated != previous/current check is not enough,
  // because any third game buffer differs from both while
  // still being a game buffer the game will flip to. With
  // game_start != 0 an absolute index must never be compared
  // against registered_count as if the range started at 0:
  // main.c records registered_count as game_num + 1, so the
  // range check below is start-aware and count is only a
  // lower bound (>= game_num + 1).
  int32_t game_start;
  int32_t game_num;
} PneOwnFlipProofInput;
static inline const char* pne_own_flip_proof_blocker(
    const PneOwnFlipProofInput* in) {
  if (!in || !in->executed) return "own_flip_not_executed";
  if (in->flip_result != 0) return "own_flip_failed";
  if (!in->generation || in->generation != in->proof_generation)
    return "own_flip_stale_generation";
  if (in->game_start < 0 || in->game_num < 2 ||
      in->game_num > 16 ||
      in->generated_index != in->game_start + in->game_num ||
      in->registered_count < (uint32_t)in->game_num + 1u ||
      in->previous_index < in->game_start ||
      in->previous_index >= in->game_start + in->game_num ||
      in->current_index < in->game_start ||
      in->current_index >= in->game_start + in->game_num ||
      // Previous and current are two distinct real frames:
      // the same buffer presenting again after the generated
      // flip is not the plain-flip fallback frame.
      in->previous_index == in->current_index)
    return "own_flip_surface_invalid";
  if (!in->previous_present_us ||
      in->generated_present_us <= in->previous_present_us ||
      in->current_present_us <= in->generated_present_us)
    return "own_flip_pacing_invalid";
  const uint64_t interval =
      in->current_present_us - in->previous_present_us;
  // The tolerance is the cadence stability bound, not a
  // caller-chosen pass width: an unbounded tolerance made
  // any generated present between the real frames "midpoint".
  if (in->midpoint_tolerance_us > interval / 8)
    return "own_flip_pacing_invalid";
  const uint64_t midpoint = in->previous_present_us + interval / 2;
  const uint64_t skew = in->generated_present_us > midpoint
      ? in->generated_present_us - midpoint
      : midpoint - in->generated_present_us;
  if (skew > in->midpoint_tolerance_us)
    return "own_flip_pacing_invalid";
  if (!in->fallback_observed) return "own_flip_fallback_unproven";
  return "none";
}
static inline int pne_own_flip_proven(
    const PneOwnFlipProofInput* in) {
  const char* b = pne_own_flip_proof_blocker(in);
  return b[0] == 'n' && b[1] == 'o' && b[2] == 'n' && b[3] == 'e';
}
#ifdef __cplusplus
}
#endif
