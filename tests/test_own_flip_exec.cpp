// Host tests for own_flip_exec.h pure logic. Synthetic event
// sequences only: they prove the executor state machine and
// fail-closed blockers, never a flip on the console. Device
// proof still requires the observed-event sequence judged by
// pne_own_flip_proof_blocker on the PS4 Pro.
#include "own_flip_exec.h"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <initializer_list>
namespace {
bool eq(const char* a, const char* b) { return std::strcmp(a, b) == 0; }
PneOwnFlipExecInput good_input() {
  PneOwnFlipExecInput in{};
  in.plan.blocker = "none";
  in.plan.interval_us = 16666;
  in.surface_qualified = 1;
  in.opt_in = 1;
  in.status_ok = 1;
  in.current_buffer = 1;
  in.game_start = 0;
  in.game_num = 3;
  in.num_gpu_pending = 0;
  in.measured_copy_us = 2000;
  in.generation = 2;
  return in;
}
}  // namespace
int main() {
  // Opt-in: exact token only.
  assert(pne_own_flip_opt_in_parse("own_flip_opt_in=1", 17));
  assert(pne_own_flip_opt_in_parse("own_flip_opt_in=1\n", 18));
  assert(!pne_own_flip_opt_in_parse("own_flip_opt_in=0", 17));
  assert(!pne_own_flip_opt_in_parse(" own_flip_opt_in=1", 18));
  assert(!pne_own_flip_opt_in_parse(nullptr, 0));

  // Pending evidence: device-observed pending=3 stays min=3.
  PneOwnFlipPendingEvidence e{};
  pne_own_flip_pending_reset(&e, 2);
  for (int i = 0; i < 30; ++i)
    pne_own_flip_pending_add(&e, 2, 0, 3, 1);
  assert(e.samples == 30 && e.min_pending == 3 &&
         e.max_pending == 3 && e.min_gpu_pending == 1 &&
         e.max_zero_streak == 0);
  pne_own_flip_pending_add(&e, 2, 0, 0, 0);
  assert(e.min_pending == 0 && e.max_zero_streak == 1);
  // Failed status and generation change never pollute min.
  pne_own_flip_pending_add(&e, 2, -1, 0, 0);
  assert(e.samples == 31);
  pne_own_flip_pending_add(&e, 3, 0, 3, 1);
  assert(e.generation == 3 && e.samples == 1 &&
         e.min_pending == 3);

  // Surface qualification: exactly start+num, exact attr,
  // distinct address, full size, same generation.
  PneOwnFlipSurfaceInput s{};
  s.generated_index = 3; s.game_start = 0; s.game_num = 3;
  s.attr_exact = 1; s.address_distinct = 1;
  s.register_result = 0; s.pitch = 3840; s.height = 2160;
  s.surface_bytes = pne_own_flip_surface_bytes(3840, 2160);
  s.generation = 2; s.surface_generation = 2;
  assert(s.surface_bytes == 3840ull * 2160ull * 4ull);
  assert(pne_own_flip_surface_qualified(&s));
  PneOwnFlipSurfaceInput bad = s; bad.generated_index = 2;
  assert(eq(pne_own_flip_surface_blocker(&bad),
            "own_flip_surface_index_invalid"));
  bad = s; bad.surface_bytes -= 4;
  assert(eq(pne_own_flip_surface_blocker(&bad),
            "own_flip_surface_too_small"));
  bad = s; bad.surface_generation = 1;
  assert(eq(pne_own_flip_surface_blocker(&bad),
            "own_flip_surface_stale_generation"));
  bad = s; bad.address_distinct = 0;
  assert(eq(pne_own_flip_surface_blocker(&bad),
            "own_flip_surface_address_alias"));

  // Copy budget: unmeasured or over half-interval never ok.
  assert(pne_own_flip_copy_budget_ok(2000, 16666));
  assert(!pne_own_flip_copy_budget_ok(0, 16666));
  assert(!pne_own_flip_copy_budget_ok(8000, 16666));

  // Decide: planner blocker propagates (pending=3 case).
  PneOwnFlipExec x; pne_own_flip_exec_init(&x);
  assert(eq(pne_own_flip_exec_blocker(&x),
            "own_flip_not_executed"));
  auto in = good_input();
  in.plan.blocker = "own_flip_pending_flips";
  assert(eq(pne_own_flip_exec_decide(&x, &in),
            "own_flip_pending_flips"));
  in = good_input(); in.opt_in = 0;
  assert(eq(pne_own_flip_exec_decide(&x, &in),
            "own_flip_opt_in_missing"));
  in = good_input(); in.num_gpu_pending = 1;
  assert(eq(pne_own_flip_exec_decide(&x, &in),
            "own_flip_gpu_pending"));
  in = good_input();
  assert(eq(pne_own_flip_exec_decide(&x, &in), "none"));

  // One-shot happy path: submit -> generated at midpoint ->
  // game fallback; v9 verifier accepts the assembled proof.
  pne_own_flip_exec_record_submit(&x, 2, 3, 1, 4, 0, 3, 16666,
                                  100000, 104000, 0);
  assert(eq(pne_own_flip_exec_decide(&x, &in),
            "own_flip_already_attempted"));
  assert(pne_own_flip_exec_observe(&x, 2, 0, 3, 0, 3, 108333));
  assert(eq(pne_own_flip_exec_blocker(&x),
            "own_flip_awaiting_fallback"));
  assert(pne_own_flip_exec_observe(&x, 2, 0, 2, 0, 3, 116666));
  assert(x.state == PNE_OWN_FLIP_DONE);
  assert(eq(pne_own_flip_exec_blocker(&x), "none"));

  // VSYNC-paced present (next vblank, not midpoint) fails
  // pacing honestly instead of proving.
  PneOwnFlipExec y; pne_own_flip_exec_init(&y);
  pne_own_flip_exec_record_submit(&y, 2, 3, 1, 4, 0, 3, 16666,
                                  100000, 104000, 0);
  assert(pne_own_flip_exec_observe(&y, 2, 0, 3, 0, 3, 116666));
  assert(pne_own_flip_exec_observe(&y, 2, 0, 2, 0, 3, 125000));
  assert(eq(pne_own_flip_exec_blocker(&y),
            "own_flip_pacing_invalid"));

  // Timeout / generation change / failed flip latch forever.
  PneOwnFlipExec z; pne_own_flip_exec_init(&z);
  pne_own_flip_exec_record_submit(&z, 2, 3, 1, 4, 0, 3, 16666,
                                  100000, 104000, 0);
  assert(pne_own_flip_exec_observe(&z, 2, 0, 2, 0, 3, 200000));
  assert(eq(pne_own_flip_exec_blocker(&z),
            "own_flip_present_timeout"));
  PneOwnFlipExec w; pne_own_flip_exec_init(&w);
  pne_own_flip_exec_record_submit(&w, 2, 3, 1, 4, 0, 3, 16666,
                                  100000, 104000, -1);
  assert(eq(pne_own_flip_exec_blocker(&w), "own_flip_failed"));

  // game_start != 0 happy path: game buffers 2..4, generated
  // exactly 2+3 = 5, registered = 3+1 = 4. The assembled proof
  // carries the range and the v9 verifier accepts it.
  PneOwnFlipExec g; pne_own_flip_exec_init(&g);
  pne_own_flip_exec_record_submit(&g, 2, 5, 2, 4, 2, 3, 16666,
                                  100000, 104000, 0);
  assert(pne_own_flip_exec_observe(&g, 2, 0, 5, 2, 3, 108333));
  assert(pne_own_flip_exec_observe(&g, 2, 0, 4, 2, 3, 116666));
  assert(g.state == PNE_OWN_FLIP_DONE);
  assert(eq(pne_own_flip_exec_blocker(&g), "none"));
  {
    const PneOwnFlipProofInput p = pne_own_flip_exec_proof(&g);
    assert(p.game_start == 2 && p.game_num == 3 &&
           p.generated_index == 5);
    assert(pne_own_flip_proven(&p));
  }
  // Generated index inside the game range never proves, even
  // with a textbook present/fallback sequence: buffer 4 here
  // is a game buffer (2..4), not the generated surface.
  PneOwnFlipExec h; pne_own_flip_exec_init(&h);
  pne_own_flip_exec_record_submit(&h, 2, 4, 2, 4, 2, 3, 16666,
                                  100000, 104000, 0);
  assert(pne_own_flip_exec_observe(&h, 2, 0, 4, 2, 3, 108333));
  assert(pne_own_flip_exec_observe(&h, 2, 0, 3, 2, 3, 116666));
  assert(h.state == PNE_OWN_FLIP_DONE);
  assert(eq(pne_own_flip_exec_blocker(&h),
            "own_flip_surface_invalid"));
  {
    const PneOwnFlipProofInput p = pne_own_flip_exec_proof(&h);
    assert(!pne_own_flip_proven(&p));
  }

  // Timeout with a failed status: a failed GetFlipStatus
  // before the deadline neither latches nor consumes the
  // attempt (the honest present still lands), but once the
  // clock is past the deadline the executor latches on the
  // failed status alone -- it never waits forever.
  PneOwnFlipExec t; pne_own_flip_exec_init(&t);
  pne_own_flip_exec_record_submit(&t, 2, 3, 1, 4, 0, 3, 16666,
                                  100000, 104000, 0);
  assert(!pne_own_flip_exec_observe(&t, 2, -1, 2, 0, 3, 105000));
  assert(t.state == PNE_OWN_FLIP_SUBMITTED);
  assert(pne_own_flip_exec_observe(&t, 2, 0, 3, 0, 3, 108333));
  assert(pne_own_flip_exec_observe(&t, 2, 0, 2, 0, 3, 116666));
  assert(eq(pne_own_flip_exec_blocker(&t), "none"));
  PneOwnFlipExec u; pne_own_flip_exec_init(&u);
  pne_own_flip_exec_record_submit(&u, 2, 3, 1, 4, 0, 3, 16666,
                                  100000, 104000, 0);
  assert(!pne_own_flip_exec_observe(&u, 2, -1, 2, 0, 3, 105000));
  assert(u.state == PNE_OWN_FLIP_SUBMITTED);
  assert(pne_own_flip_exec_observe(&u, 2, -1, 2, 0, 3, 200000));
  assert(u.state == PNE_OWN_FLIP_LATCHED);
  assert(eq(pne_own_flip_exec_blocker(&u),
            "own_flip_present_timeout"));
  // Same stall in PRESENTED: the generated frame presented,
  // then status keeps failing -- the missing fallback times
  // out instead of stranding the executor.
  PneOwnFlipExec v; pne_own_flip_exec_init(&v);
  pne_own_flip_exec_record_submit(&v, 2, 3, 1, 4, 0, 3, 16666,
                                  100000, 104000, 0);
  assert(pne_own_flip_exec_observe(&v, 2, 0, 3, 0, 3, 108333));
  assert(v.state == PNE_OWN_FLIP_PRESENTED);
  assert(!pne_own_flip_exec_observe(&v, 2, -1, 2, 0, 3, 109000));
  assert(v.state == PNE_OWN_FLIP_PRESENTED);
  assert(pne_own_flip_exec_observe(&v, 2, -1, 2, 0, 3, 200000));
  assert(v.state == PNE_OWN_FLIP_LATCHED);
  assert(eq(pne_own_flip_exec_blocker(&v),
            "own_flip_fallback_timeout"));
  // Content honesty: midpoint own-flip never authorizes
  // generated presentation, raw-copy or synthesized; the
  // content label is recorded, nothing more.
  for (const int synthesized : {0, 1}) {
    PneOwnFlipExec w; pne_own_flip_exec_init(&w);
    pne_own_flip_exec_set_content(&w, synthesized);
    assert(w.content_synthesized == synthesized);
    pne_own_flip_exec_record_submit(&w, 2, 3, 1, 4, 0, 3,
                                    33332, 100000, 108333, 0);
    assert(!pne_own_flip_may_present_generated(&w));
    assert(pne_own_flip_exec_observe(&w, 2, 0, 3, 0, 3,
                                     116666));
    assert(pne_own_flip_exec_observe(&w, 2, 0, 2, 0, 3,
                                     133332));
    assert(w.state == PNE_OWN_FLIP_DONE);
    assert(!pne_own_flip_may_present_generated(&w));
    // Generation-aware proof: proven for its registration,
    // stale for the next; observe() latches DONE on a
    // generation change instead of proving forever.
    assert(pne_own_flip_exec_proven_for_generation(&w, 2));
    assert(!pne_own_flip_exec_proven_for_generation(&w, 3));
    // Relabelling / re-recording after DONE must not stick.
    pne_own_flip_exec_set_content(&w, !synthesized);
    assert(w.content_synthesized == synthesized);
    pne_own_flip_exec_record_submit(&w, 3, 3, 1, 4, 0, 3,
                                    33332, 200000, 208333, 0);
    assert(w.state == PNE_OWN_FLIP_DONE && w.generation == 2);
    assert(pne_own_flip_exec_observe(&w, 3, 0, 1, 0, 3,
                                     233332));
    assert(w.state == PNE_OWN_FLIP_LATCHED);
    assert(eq(pne_own_flip_exec_blocker(&w),
              "own_flip_stale_generation"));
  }
  // Copy budget overflow: a near-UINT64_MAX measured copy
  // wrapped measured+guard back under half the interval.
  assert(!pne_own_flip_copy_budget_ok(~0ull - 500, 33332));
  assert(pne_own_flip_copy_budget_ok(2000, 33332));
  return 0;
}
