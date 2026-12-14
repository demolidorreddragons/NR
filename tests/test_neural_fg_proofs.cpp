#include "neural_fg_proofs.h"
#include <cassert>
#include <cstdio>
#include <cstring>
int main() {
  PneDescriptorProofInput d{0, 0, 1, 4096, 0, 0x40002000ull};
  assert(pne_descriptor_qualified(&d));
  d.mismatches = 1; assert(!pne_descriptor_qualified(&d));
  d.mismatches = 0; d.pixels_checked = 4095;
  assert(!pne_descriptor_qualified(&d));
  d.pixels_checked = 4096; d.descriptor_table_addr = 0x100000000ull;
  assert(!pne_descriptor_qualified(&d));
  d.descriptor_table_addr = 0x40002000ull; d.fence_label_seen = 0;
  assert(!pne_descriptor_qualified(&d));

  // Exact descriptor blocker per failure, proof order.
  d = {0, 0, 1, 4096, 0, 0x40002000ull};
  assert(std::strcmp(pne_descriptor_proof_blocker(&d),
                     "none") == 0);
  assert(std::strcmp(pne_descriptor_proof_blocker(nullptr),
                     "descriptor_proof_input_missing") == 0);
  d.submit_result = -1;
  assert(std::strcmp(pne_descriptor_proof_blocker(&d),
                     "descriptor_submit_failed") == 0);
  d.submit_result = 0; d.done_result = -1;
  assert(std::strcmp(pne_descriptor_proof_blocker(&d),
                     "descriptor_submit_done_failed") == 0);
  d.done_result = 0; d.fence_label_seen = 0;
  assert(std::strcmp(pne_descriptor_proof_blocker(&d),
                     "descriptor_fence_label_missing") == 0);
  d.fence_label_seen = 1; d.pixels_checked = 4095;
  assert(std::strcmp(pne_descriptor_proof_blocker(&d),
                     "descriptor_pixels_incomplete") == 0);
  d.pixels_checked = 4096; d.mismatches = 3;
  assert(std::strcmp(pne_descriptor_proof_blocker(&d),
                     "descriptor_pixel_mismatches") == 0);
  d.mismatches = 0; d.descriptor_table_addr = 0x100000000ull;
  assert(std::strcmp(pne_descriptor_proof_blocker(&d),
                     "descriptor_table_not_low") == 0);
  // Table straddling 4 GiB is not low, even starting below.
  d.descriptor_table_addr = 0xFFFFFFF8ull;
  assert(!pne_descriptor_qualified(&d));
  assert(std::strcmp(pne_descriptor_proof_blocker(&d),
                     "descriptor_table_not_low") == 0);
  d.descriptor_table_addr = 0xFFFFFFF0ull;
  assert(pne_descriptor_qualified(&d));

  PneSemanticsProofInput s{0, 0, 0, 1, 1};
  assert(!pne_semantics_complete(&s));
  assert(std::strcmp(pne_semantics_proof_blocker(&s),
                     "boundary_vectors_missing") == 0);
  s = {4, 128, 1, 1, 1, 1};
  assert(pne_semantics_complete(&s));
  s.max_abs_err_milli = 2;
  assert(!pne_semantics_complete(&s));
  s.max_abs_err_milli = 1; s.evidence_pinned = 0;
  assert(!pne_semantics_complete(&s));
  assert(std::strcmp(pne_semantics_proof_blocker(&s),
                     "boundary_vectors_unpinned") == 0);
  s.evidence_pinned = 1; s.export_verified = 0;
  assert(!pne_semantics_complete(&s));

  PneOwnFlipProofInput f{};
  assert(!pne_own_flip_proven(&f));
  assert(std::strcmp(pne_own_flip_proof_blocker(&f),
                     "own_flip_not_executed") == 0);
  // Consistent shape: game buffers 0..2, generated exactly
  // start+num = 3, registered = num+1 = 4.
  f = {1, 0, 3, 0, 1, 4, 7, 7, 1000, 9000, 17000, 500, 1, 0, 3};
  assert(pne_own_flip_proven(&f));
  f.generated_index = 1; assert(!pne_own_flip_proven(&f));
  f.generated_index = 2; f.generated_present_us = 12000;
  assert(!pne_own_flip_proven(&f));
  f.generated_present_us = 9000; f.fallback_observed = 0;
  assert(!pne_own_flip_proven(&f));
  f.fallback_observed = 1; f.proof_generation = 6;
  assert(!pne_own_flip_proven(&f));

  // game_start != 0: game buffers 2..4, generated exactly
  // 2+3 = 5, registered = 3+1 = 4 (count from the range, not
  // an absolute index bound).
  f = {1, 0, 5, 2, 3, 4, 7, 7, 1000, 9000, 17000, 500, 1, 2, 3};
  assert(pne_own_flip_proven(&f));
  f.generated_index = 4;  // a game buffer, not the generated one
  assert(!pne_own_flip_proven(&f));
  assert(std::strcmp(pne_own_flip_proof_blocker(&f),
                     "own_flip_surface_invalid") == 0);
  f.generated_index = 5; f.previous_index = 1;  // below the range
  assert(!pne_own_flip_proven(&f));
  assert(std::strcmp(pne_own_flip_proof_blocker(&f),
                     "own_flip_surface_invalid") == 0);
  f.previous_index = 2; f.current_index = 5;  // current is generated
  assert(!pne_own_flip_proven(&f));
  f.current_index = 3; f.game_start = 0;  // range no longer matches
  assert(!pne_own_flip_proven(&f));
  // Previous == current is one real frame, not a fallback
  // pair; an unbounded midpoint tolerance is not pacing.
  f = {1, 0, 3, 1, 1, 4, 7, 7, 1000, 9000, 17000, 500, 1, 0, 3};
  assert(!pne_own_flip_proven(&f));
  f = {1, 0, 3, 0, 1, 4, 7, 7, 1000, 2000, 17000, 999999, 1, 0, 3};
  assert(!pne_own_flip_proven(&f));
  assert(std::strcmp(pne_own_flip_proof_blocker(&f),
                     "own_flip_pacing_invalid") == 0);
  f.game_start = 2; f.game_num = 0;  // unrecorded range fails closed
  assert(!pne_own_flip_proven(&f));
  assert(std::strcmp(pne_own_flip_proof_blocker(&f),
                     "own_flip_surface_invalid") == 0);
  std::printf("neural_fg_proofs ok\n");
}
