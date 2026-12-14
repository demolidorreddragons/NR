#include "boundary_vectors.h"
#include "own_flip_probe.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
namespace {
void put32(std::vector<uint8_t>* v, uint32_t x) {
  v->push_back(x & 0xff); v->push_back((x >> 8) & 0xff);
  v->push_back((x >> 16) & 0xff); v->push_back((x >> 24) & 0xff);
}
// Synthetic fixture: proves parser/gate behaviour only, never
// model semantics (docs/NEURAL_EVIDENCE_GATES.md rule).
std::vector<uint8_t> fixture(int32_t err_milli) {
  std::vector<uint8_t> v;
  const char magic[8] = {'P','N','E','B','V','0','0','1'};
  v.insert(v.end(), magic, magic + 8);
  put32(&v, 1); put32(&v, 4); put32(&v, 2);  // tol 2 milli
  uint8_t sha[32];
  assert(pne_bv_export_sha(sha));
  v.insert(v.end(), sha, sha + 32);
  const uint32_t blocks[4] = {48, 56, 62, 66};
  for (uint32_t b : blocks) {
    const uint32_t c = pne_bv_channels(b);
    put32(&v, b); put32(&v, 2 * c); put32(&v, c);
    put32(&v, 8); put32(&v, 8); put32(&v, 16); put32(&v, 16);
    put32(&v, 1); put32(&v, 0); put32(&v, 16);
    for (int i = 0; i < 16; ++i) {
      put32(&v, (uint32_t)(1000 + i));
      put32(&v, (uint32_t)(1000 + i - err_milli));
    }
  }
  return v;
}
}  // namespace
int main() {
  // Missing / malformed fail closed.
  auto r = pne_boundary_vectors_parse(nullptr, 0, PNE_BOUNDARY_VECTORS_PIN);
  assert(std::strcmp(r.blocker, "boundary_vectors_missing") == 0);
  auto v = fixture(1);
  // Structurally exact but unpinned: stats computed, no proof.
  r = pne_boundary_vectors_parse(v.data(), (uint32_t)v.size(),
                                 PNE_BOUNDARY_VECTORS_PIN);
  assert(std::strcmp(r.blocker, "boundary_vectors_unpinned") == 0);
  assert(r.blocks == 4 && r.min_samples == 16);
  assert(r.max_abs_err_milli == 1 && r.tolerance_milli == 2);
  auto s = pne_boundary_vectors_proof(&r, 1);
  assert(!pne_semantics_complete(&s));
  // Exact pin + error within tolerance closes; wrong pin and
  // over-tolerance error do not.
  uint8_t pin[32];
  std::memcpy(pin, r.file_sha256, 32);
  r = pne_boundary_vectors_parse(v.data(), (uint32_t)v.size(), pin);
  assert(std::strcmp(r.blocker, "none") == 0);
  s = pne_boundary_vectors_proof(&r, 1);
  assert(pne_semantics_complete(&s));
  s = pne_boundary_vectors_proof(&r, 0);
  assert(!pne_semantics_complete(&s));
  pin[0] ^= 1;
  r = pne_boundary_vectors_parse(v.data(), (uint32_t)v.size(), pin);
  assert(std::strcmp(r.blocker, "boundary_vectors_pin_mismatch") == 0);
  auto bad = fixture(3);
  r = pne_boundary_vectors_parse(bad.data(), (uint32_t)bad.size(),
                                 PNE_BOUNDARY_VECTORS_PIN);
  std::memcpy(pin, r.file_sha256, 32);
  r = pne_boundary_vectors_parse(bad.data(), (uint32_t)bad.size(), pin);
  assert(std::strcmp(r.blocker, "boundary_vector_error") == 0);
  assert(r.max_abs_err_milli == 3);
  // Trailing byte, wrong channels, duplicate block, export
  // mismatch: all malformed/mismatch, never proof.
  auto trail = v; trail.push_back(0);
  r = pne_boundary_vectors_parse(trail.data(), (uint32_t)trail.size(), pin);
  assert(std::strcmp(r.blocker, "boundary_vectors_malformed") == 0);
  auto wrong_c = v; wrong_c[52 + 4] ^= 1;
  r = pne_boundary_vectors_parse(wrong_c.data(),
                                 (uint32_t)wrong_c.size(), pin);
  assert(std::strcmp(r.blocker, "boundary_vectors_malformed") == 0);
  auto wrong_export = v; wrong_export[20] ^= 1;
  r = pne_boundary_vectors_parse(wrong_export.data(),
                                 (uint32_t)wrong_export.size(), pin);
  assert(std::strcmp(r.blocker,
                     "boundary_vectors_export_mismatch") == 0);

  // Cadence: 30 stable 60 Hz intervals prove pacing; a hitch
  // or generation change resets the streak.
  PneFlipCadence cad{};
  pne_flip_cadence_reset(&cad, 7);
  uint64_t t = 1000000;
  pne_flip_cadence_add(&cad, 7, t);
  for (int i = 0; i < 30; ++i) {
    t += 16666;
    pne_flip_cadence_add(&cad, 7, t);
  }
  assert(cad.intervals == 30);
  assert(pne_flip_cadence_avg_us(&cad) == 16666);
  assert(pne_flip_cadence_jitter_us(&cad) == 0);
  PneOwnFlipPlanInput in{1, &cad, 7, 0, 0, 0, t + 1000};
  auto plan = pne_own_flip_plan(&in);
  assert(std::strcmp(plan.blocker,
                     "own_flip_generated_surface_missing") == 0);
  in.generated_surface_ready = 1;
  plan = pne_own_flip_plan(&in);
  assert(std::strcmp(plan.blocker, "own_flip_opt_in_missing") == 0);
  in.opt_in = 1;
  plan = pne_own_flip_plan(&in);
  assert(std::strcmp(plan.blocker, "none") == 0);
  assert(plan.midpoint_us == t + 8333);
  assert(plan.submit_by_us == t + 7333);
  in.now_us = t + 8000;
  plan = pne_own_flip_plan(&in);
  assert(std::strcmp(plan.blocker, "own_flip_midpoint_missed") == 0);
  in.now_us = t + 1000; in.num_flip_pending = 3;
  plan = pne_own_flip_plan(&in);
  assert(std::strcmp(plan.blocker, "own_flip_pending_flips") == 0);
  in.num_flip_pending = 0; in.submit_flip_resolved = 0;
  plan = pne_own_flip_plan(&in);
  assert(std::strcmp(plan.blocker,
                     "own_flip_symbol_unresolved") == 0);
  in.submit_flip_resolved = 1;
  pne_flip_cadence_add(&cad, 7, t + 200000);  // hitch resets
  assert(cad.intervals == 0);
  plan = pne_own_flip_plan(&in);
  assert(std::strcmp(plan.blocker,
                     "own_flip_cadence_unproven") == 0);
  // Unstable cadence blocks even with enough intervals.
  pne_flip_cadence_reset(&cad, 7);
  t = 1000000;
  pne_flip_cadence_add(&cad, 7, t);
  for (int i = 0; i < 30; ++i) {
    t += (i % 2) ? 12000 : 21000;
    pne_flip_cadence_add(&cad, 7, t);
  }
  in.now_us = t + 1000;
  plan = pne_own_flip_plan(&in);
  assert(std::strcmp(plan.blocker,
                     "own_flip_cadence_unstable") == 0);
  // Device 2026-12-14: one in-range hitch (16 ms jitter)
  // latched cumulative max-min jitter for the generation,
  // so FG surface prep/substitute never armed at 30 fps.
  // Recent-window jitter: the hitch blocks while inside
  // the window and expires after 30 stable intervals --
  // same thresholds, current pacing only.
  pne_flip_cadence_reset(&cad, 7);
  t = 1000000;
  pne_flip_cadence_add(&cad, 7, t);
  t += 17000; pne_flip_cadence_add(&cad, 7, t);  // hitch pair
  t += 49665; pne_flip_cadence_add(&cad, 7, t);
  for (int i = 0; i < 28; ++i) {
    t += 33365;
    pne_flip_cadence_add(&cad, 7, t);
  }
  assert(pne_flip_cadence_jitter_us(&cad) > 16000);
  in.now_us = t + 1000;
  plan = pne_own_flip_plan(&in);
  assert(std::strcmp(plan.blocker,
                     "own_flip_cadence_unstable") == 0);
  for (int i = 0; i < 30; ++i) {
    t += 33365;
    pne_flip_cadence_add(&cad, 7, t);
  }
  assert(pne_flip_cadence_jitter_us(&cad) == 0);
  assert(pne_flip_cadence_avg_us(&cad) == 33365);
  in.now_us = t + 1000;
  in.num_flip_pending = 2;
  plan = pne_own_flip_plan(&in);
  // Cadence stable again: planner reaches the pending
  // blocker, which is exactly what FG surface prep allows.
  assert(std::strcmp(plan.blocker,
                     "own_flip_pending_flips") == 0);
  std::printf("boundary_own_flip ok\n");
}
