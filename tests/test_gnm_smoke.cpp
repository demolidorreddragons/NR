// GNM smoke opt-in + fail-closed verdict over the real
// probe steps (alloc/map/cpu-rw/dispatch submit/fence
// label/readback). No step defaults to proven.
#include <cassert>
#include <cstring>
#include "gnm_smoke.h"

int main() {
  assert(pne_gnm_smoke_opt_in_parse("PNE_GNM_SMOKE_V1", 16));
  assert(pne_gnm_smoke_opt_in_parse("PNE_GNM_SMOKE_V1\n", 17));
  assert(!pne_gnm_smoke_opt_in_parse("PNE_GNM_SMOKE_V1 ", 17));
  assert(!pne_gnm_smoke_opt_in_parse("PNE_GNM_SMOKE_V2", 16));
  assert(!pne_gnm_smoke_opt_in_parse("", 0));
  assert(!pne_gnm_smoke_opt_in_parse(nullptr, 16));

  PneGnmSmokeSteps s{};
  s.opt_in = 1; s.alloc_result = 0; s.map_result = 0;
  s.cpu_rw_ok = 1; s.submit_result = 0; s.fence_label_seen = 1;
  s.pixels = 8294400; s.mismatches = 0;
  assert(pne_gnm_smoke_qualified(&s));
  assert(std::strcmp(pne_gnm_smoke_blocker(&s), "none") == 0);

  // Every single-step failure fails closed, named.
  PneGnmSmokeSteps t = s; t.opt_in = 0;
  assert(!pne_gnm_smoke_qualified(&t));
  assert(std::strcmp(pne_gnm_smoke_blocker(&t),
                     "gnm_smoke_opt_in_absent") == 0);
  t = s; t.alloc_result = -1;
  assert(std::strcmp(pne_gnm_smoke_blocker(&t),
                     "gnm_smoke_alloc_failed") == 0);
  t = s; t.map_result = -1;
  assert(std::strcmp(pne_gnm_smoke_blocker(&t),
                     "gnm_smoke_map_failed") == 0);
  t = s; t.cpu_rw_ok = 0;
  assert(std::strcmp(pne_gnm_smoke_blocker(&t),
                     "gnm_smoke_cpu_rw_unproven") == 0);
  t = s; t.submit_result = 0x7fffffff;  // never ran
  assert(std::strcmp(pne_gnm_smoke_blocker(&t),
                     "gnm_smoke_dispatch_submit_failed") == 0);
  t = s; t.fence_label_seen = 0;
  assert(std::strcmp(pne_gnm_smoke_blocker(&t),
                     "gnm_smoke_fence_label_timeout") == 0);
  t = s; t.pixels = 0;
  assert(std::strcmp(pne_gnm_smoke_blocker(&t),
                     "gnm_smoke_readback_empty") == 0);
  t = s; t.mismatches = 1;
  assert(std::strcmp(pne_gnm_smoke_blocker(&t),
                     "gnm_smoke_readback_mismatch") == 0);
  assert(!pne_gnm_smoke_qualified(nullptr));
  return 0;
}
