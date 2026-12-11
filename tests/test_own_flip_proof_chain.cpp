// Host end-to-end proof for the own-flip chain (v15, front 7).
// Drives the whole chain from device-shaped inputs to the v9
// judged proof, through the same functions main.c calls, in the
// same order main.c calls them -- nothing hand-waves a step:
//   opt-in (exact token) -> stable cadence -> pending evidence
//   (min_pending) -> phase verdict -> planner (real cadence,
//   pending==0) -> midpoint decide -> ONE submit only when
//   decide closed with "none" -> generated present observed at
//   the midpoint -> game fallback observed -> proof "none".
// Synthetic event sequences only: they prove the chain closes
// when min_pending=0 is observed, never a flip on the console.
// Device proof still requires the same observed-event sequence
// judged by pne_own_flip_proof_blocker on the PS4 Pro. Klog v13
// shape (pending 1-2 at every phase, max_zero_streak=0) is the
// negative control: no decide closes, no submit, proof stays
// own_flip_not_executed, and no gate is relaxed to get there.
#include "fg_pending_diag.h"
#include "neural_fg_proofs.h"
#include <cassert>
#include <cstdint>
#include <cstring>
namespace {
bool eq(const char* a, const char* b) { return std::strcmp(a, b) == 0; }
constexpr uint64_t kInterval = 33332;  // 30 fps title shape
constexpr uint64_t kGen = 2;
constexpr int32_t kGameStart = 0;
constexpr int32_t kGameNum = 3;
constexpr int32_t kGenerated = 3;  // game_start + game_num
constexpr uint64_t kT0 = 1000000;
constexpr uint64_t kLastEvent = kT0 + 40 * kInterval;  // 2333280
constexpr uint64_t kQuarter = kLastEvent + (kInterval + 3) / 4;
constexpr uint64_t kSubmitUs = kLastEvent + 9000;

PneFlipCadence stable_cadence() {
  PneFlipCadence c{};
  pne_flip_cadence_reset(&c, kGen);
  uint64_t t = kT0;
  pne_flip_cadence_add(&c, kGen, t);
  for (int i = 0; i < 40; ++i) {
    t += kInterval;
    pne_flip_cadence_add(&c, kGen, t);
  }
  return c;
}

PneOwnFlipSurfaceInput qualified_surface() {
  PneOwnFlipSurfaceInput s{};
  s.generated_index = kGenerated;
  s.game_start = kGameStart;
  s.game_num = kGameNum;
  s.attr_exact = 1;
  s.address_distinct = 1;
  s.register_result = 0;
  s.pitch = 3840;
  s.height = 2160;
  s.surface_bytes = pne_own_flip_surface_bytes(3840, 2160);
  s.generation = kGen;
  s.surface_generation = kGen;
  return s;
}

PneFgMidpointInput midpoint_input(const PneFlipCadence* cadence,
                                  int32_t pending,
                                  int32_t gpu_pending, int opt_in,
                                  int surface_ready, uint64_t now_us,
                                  int32_t current,
                                  uint64_t copy_us) {
  PneFgMidpointInput in{};
  in.plan.submit_flip_resolved = 1;
  in.plan.cadence = cadence;
  in.plan.generation = kGen;
  in.plan.num_flip_pending = pending;
  in.plan.generated_surface_ready = surface_ready;
  in.plan.opt_in = opt_in;
  in.plan.now_us = now_us;
  in.surface_qualified = surface_ready;
  in.status_ok = 1;
  in.current_buffer = current;
  in.event_current = 1;
  in.game_start = kGameStart;
  in.game_num = kGameNum;
  in.num_gpu_pending = gpu_pending;
  in.measured_copy_us = copy_us;
  return in;
}

// Mirrors main.c exactly: a submission is recorded ONLY when the
// decide string closed with "none". Returns 1 on a submit.
int submit_only_on_decide_none(PneOwnFlipExec* x,
                               const char* decide,
                               uint64_t submit_us) {
  if (!eq(decide, "none")) return 0;
  pne_own_flip_exec_record_submit(x, kGen, kGenerated, 1, 4,
                                  kGameStart, kGameNum, kInterval,
                                  kLastEvent, submit_us, 0);
  return 1;
}

void feed_phase(PneFgPendingPhase* d, int32_t p0, int32_t p1,
                int32_t p2, int32_t p3, int32_t g1, int32_t g2) {
  for (uint32_t i = 0; i < PNE_FG_PHASE_MIN_SAMPLES; ++i) {
    const uint64_t last = kT0 + i * kInterval;
    assert(pne_fg_pending_phase_add(d, kGen, 0, p0, 1, last,
                                    kInterval, last) == 0);
    assert(pne_fg_pending_phase_add(d, kGen, 0, p1, g1, last,
                                    kInterval,
                                    last + (kInterval + 3) / 4) ==
           1);
    assert(pne_fg_pending_phase_add(d, kGen, 0, p2, g2, last,
                                    kInterval,
                                    last + kInterval / 2) == 2);
    assert(pne_fg_pending_phase_add(d, kGen, 0, p3, 1, last,
                                    kInterval,
                                    last + (kInterval * 3) / 4) ==
           3);
  }
}
}  // namespace
int main() {
  // A. Klog v13 device shape (negative control): pending 1-2 at
  //    every phase, never 0, max_zero_streak=0. No decide closes,
  //    no submit is recorded, proof stays not-executed.
  PneOwnFlipPendingEvidence ev{};
  pne_own_flip_pending_reset(&ev, kGen);
  for (int i = 0; i < 30; ++i)
    pne_own_flip_pending_add(&ev, kGen, 0, (i % 2) ? 2 : 1, 1);
  assert(ev.samples == 30 && ev.min_pending == 1 &&
         ev.max_pending == 2 && ev.max_zero_streak == 0);
  PneFgPendingPhase phase{};
  pne_fg_pending_phase_reset(&phase, kGen);
  feed_phase(&phase, 1, 2, 1, 2, 1, 1);
  assert(pne_fg_pending_phase_coverage_proven(&phase));
  assert(eq(pne_fg_pending_phase_verdict(&phase),
            "fg_pending_never_zero_queue_blocks_midpoint"));
  PneFlipCadence cad = stable_cadence();
  assert(cad.intervals == 40 &&
         pne_flip_cadence_avg_us(&cad) == kInterval &&
         pne_flip_cadence_jitter_us(&cad) == 0);
  PneOwnFlipExec exec_a{};
  pne_own_flip_exec_init(&exec_a);
  PneOwnFlipPlan plan_a{};
  auto in_a = midpoint_input(&cad, 1, 0, 1, 1, kQuarter, 1, 2000);
  const char* decide_a =
      pne_fg_midpoint_decide(&exec_a, &in_a, &plan_a);
  assert(eq(decide_a, "own_flip_pending_flips"));
  assert(!submit_only_on_decide_none(&exec_a, decide_a,
                                     kSubmitUs));
  assert(exec_a.state == PNE_OWN_FLIP_IDLE);
  PneOwnFlipProofInput proof_a = pne_own_flip_exec_proof(&exec_a);
  assert(eq(pne_own_flip_proof_blocker(&proof_a),
            "own_flip_not_executed"));
  assert(!pne_own_flip_proven(&proof_a));

  // B. Host chain with min_pending=0: flip-instant samples are
  //    still pending=3 (v12 shape), the queue drains at the
  //    quarter phase, and every gate closes in order.
  PneOwnFlipPendingEvidence ev_b{};
  pne_own_flip_pending_reset(&ev_b, kGen);
  for (int i = 0; i < 30; ++i)
    pne_own_flip_pending_add(&ev_b, kGen, 0, 3, 1);
  assert(ev_b.min_pending == 3 && ev_b.max_zero_streak == 0);
  pne_own_flip_pending_add(&ev_b, kGen, 0, 0, 0);
  assert(ev_b.samples == 31 && ev_b.min_pending == 0 &&
         ev_b.max_zero_streak == 1);
  PneFgPendingPhase phase_b{};
  pne_fg_pending_phase_reset(&phase_b, kGen);
  feed_phase(&phase_b, 3, 0, 0, 2, 0, 0);
  assert(eq(pne_fg_pending_phase_verdict(&phase_b),
            "fg_pending_zero_window_observed"));
  assert(pne_own_flip_opt_in_parse("own_flip_opt_in=1", 17));
  assert(!pne_own_flip_opt_in_parse("own_flip_opt_in=0", 17));
  const PneOwnFlipSurfaceInput surf = qualified_surface();
  assert(surf.surface_bytes == 3840ull * 2160ull * 4ull);
  assert(pne_own_flip_surface_qualified(&surf));
  // Planner alone, real cadence, pending==0: closes, with the
  // midpoint/submit_by the submitter must respect.
  PneOwnFlipPlanInput plan_in{};
  plan_in.submit_flip_resolved = 1;
  plan_in.cadence = &cad;
  plan_in.generation = kGen;
  plan_in.num_flip_pending = 0;
  plan_in.generated_surface_ready = 1;
  plan_in.opt_in = 1;
  plan_in.now_us = kQuarter;
  const PneOwnFlipPlan plan_b = pne_own_flip_plan(&plan_in);
  assert(eq(plan_b.blocker, "none"));
  assert(plan_b.interval_us == kInterval);
  assert(plan_b.midpoint_us == kLastEvent + kInterval / 2);
  assert(plan_b.submit_by_us ==
         kLastEvent + kInterval / 2 - PNE_OWN_FLIP_SUBMIT_GUARD_US);
  assert(kSubmitUs <= plan_b.submit_by_us);
  // Flip-event decide with pending=3 stays blocked (v13 shape);
  // quarter-phase decide with pending=0 closes.
  PneOwnFlipExec exec{};
  pne_own_flip_exec_init(&exec);
  auto in_ev = midpoint_input(&cad, 3, 0, 1, 1, kQuarter, 1, 2000);
  PneOwnFlipPlan plan_ev{};
  assert(eq(pne_fg_midpoint_decide(&exec, &in_ev, &plan_ev),
            "own_flip_pending_flips"));
  auto in_q = midpoint_input(&cad, 0, 0, 1, 1, kQuarter, 1, 2000);
  PneOwnFlipPlan plan_q{};
  const char* decide =
      pne_fg_midpoint_decide(&exec, &in_q, &plan_q);
  assert(eq(decide, "none"));
  assert(eq(plan_q.blocker, "none"));
  // One-shot submit, only because decide closed; a second
  // decide after submit is already-attempted, never a resubmit.
  assert(submit_only_on_decide_none(&exec, decide, kSubmitUs));
  assert(exec.state == PNE_OWN_FLIP_SUBMITTED);
  assert(eq(pne_fg_midpoint_decide(&exec, &in_q, nullptr),
            "own_flip_already_attempted"));
  assert(!submit_only_on_decide_none(
      &exec, "own_flip_already_attempted", kSubmitUs));
  // Generated present observed exactly at the midpoint, then
  // the plain-flip game fallback observed one interval later.
  assert(pne_own_flip_exec_observe(&exec, kGen, 0, kGenerated,
                                    kGameStart, kGameNum,
                                    kLastEvent + kInterval / 2));
  assert(exec.state == PNE_OWN_FLIP_PRESENTED);
  assert(eq(pne_own_flip_exec_blocker(&exec),
            "own_flip_awaiting_fallback"));
  assert(pne_own_flip_exec_observe(&exec, kGen, 0, 2, kGameStart,
                                    kGameNum,
                                    kLastEvent + kInterval));
  assert(exec.state == PNE_OWN_FLIP_DONE);
  assert(exec.fallback_observed == 1);
  const PneOwnFlipProofInput proof = pne_own_flip_exec_proof(&exec);
  assert(proof.executed && proof.generated_index == kGenerated &&
         proof.previous_index == 1 && proof.current_index == 2 &&
         proof.registered_count == 4 && proof.generation == kGen &&
         proof.proof_generation == kGen &&
         proof.previous_present_us == kLastEvent &&
         proof.generated_present_us == kLastEvent + kInterval / 2 &&
         proof.current_present_us == kLastEvent + kInterval &&
         proof.midpoint_tolerance_us == kInterval / 8);
  assert(eq(pne_own_flip_proof_blocker(&proof), "none"));
  assert(pne_own_flip_proven(&proof));
  assert(eq(pne_own_flip_exec_blocker(&exec), "none"));

  // C. Every other gate still blocks the phase decision, and
  //    none of them records a submit: no blind flip.
  PneFgMidpointInput bad_in[7];
  const char* bad_want[7];
  bad_in[0] = midpoint_input(&cad, 0, 1, 1, 1, kQuarter, 1, 2000);
  bad_want[0] = "own_flip_gpu_pending";
  bad_in[1] = midpoint_input(&cad, 0, 0, 0, 1, kQuarter, 1, 2000);
  bad_want[1] = "own_flip_opt_in_missing";
  bad_in[2] = midpoint_input(&cad, 0, 0, 1, 0, kQuarter, 1, 2000);
  bad_want[2] = "own_flip_generated_surface_missing";
  bad_in[3] = midpoint_input(&cad, 0, 0, 1, 1, kQuarter, 2, 2000);
  bad_want[3] = "fg_midpoint_current_advanced";
  bad_in[4] = midpoint_input(&cad, 0, 0, 1, 1, kQuarter, 1, 0);
  bad_want[4] = "own_flip_copy_budget_unproven";
  bad_in[5] = midpoint_input(&cad, 0, 0, 1, 1,
                             kLastEvent + kInterval / 2, 1, 2000);
  bad_want[5] = "own_flip_midpoint_missed";
  bad_in[6] = midpoint_input(&cad, 0, 0, 1, 1, kQuarter, 1, 2000);
  bad_in[6].status_ok = 0;
  bad_want[6] = "own_flip_status_failed";
  for (int i = 0; i < 7; ++i) {
    PneOwnFlipExec ce{};
    pne_own_flip_exec_init(&ce);
    const char* d = pne_fg_midpoint_decide(&ce, &bad_in[i], nullptr);
    assert(eq(d, bad_want[i]));
    assert(!submit_only_on_decide_none(&ce, d, kSubmitUs));
    assert(ce.state == PNE_OWN_FLIP_IDLE);
    const PneOwnFlipProofInput p = pne_own_flip_exec_proof(&ce);
    assert(eq(pne_own_flip_proof_blocker(&p),
              "own_flip_not_executed"));
    assert(!pne_own_flip_proven(&p));
  }

  // D. Post-submit failures stay fail-closed, never proven.
  // VSYNC-paced present (next vblank, not the midpoint).
  PneOwnFlipExec vy{};
  pne_own_flip_exec_init(&vy);
  assert(eq(pne_fg_midpoint_decide(&vy, &in_q, nullptr), "none"));
  assert(submit_only_on_decide_none(&vy, "none", kSubmitUs));
  assert(pne_own_flip_exec_observe(&vy, kGen, 0, kGenerated,
                                    kGameStart, kGameNum,
                                    kLastEvent + kInterval));
  assert(pne_own_flip_exec_observe(&vy, kGen, 0, 2, kGameStart,
                                    kGameNum,
                                    kLastEvent + kInterval +
                                        kInterval / 2));
  assert(vy.state == PNE_OWN_FLIP_DONE);
  {
    const PneOwnFlipProofInput p = pne_own_flip_exec_proof(&vy);
    assert(eq(pne_own_flip_proof_blocker(&p),
              "own_flip_pacing_invalid"));
    assert(!pne_own_flip_proven(&p));
  }
  // Generation change after submit latches, no proof.
  PneOwnFlipExec vg{};
  pne_own_flip_exec_init(&vg);
  assert(eq(pne_fg_midpoint_decide(&vg, &in_q, nullptr), "none"));
  assert(submit_only_on_decide_none(&vg, "none", kSubmitUs));
  assert(pne_own_flip_exec_observe(&vg, kGen + 1, 0, kGenerated,
                                    kGameStart, kGameNum,
                                    kLastEvent + kInterval / 2));
  assert(vg.state == PNE_OWN_FLIP_LATCHED);
  assert(eq(pne_own_flip_exec_blocker(&vg),
            "own_flip_stale_generation"));
  {
    const PneOwnFlipProofInput p = pne_own_flip_exec_proof(&vg);
    assert(!pne_own_flip_proven(&p));
  }
  // Generated never presents within 3 intervals: timeout latches.
  PneOwnFlipExec vt{};
  pne_own_flip_exec_init(&vt);
  assert(eq(pne_fg_midpoint_decide(&vt, &in_q, nullptr), "none"));
  assert(submit_only_on_decide_none(&vt, "none", kSubmitUs));
  assert(pne_own_flip_exec_observe(&vt, kGen, 0, 2, kGameStart,
                                    kGameNum,
                                    kLastEvent + 4 * kInterval));
  assert(vt.state == PNE_OWN_FLIP_LATCHED);
  assert(eq(pne_own_flip_exec_blocker(&vt),
            "own_flip_present_timeout"));
  {
    const PneOwnFlipProofInput p = pne_own_flip_exec_proof(&vt);
    assert(!pne_own_flip_proven(&p));
  }
  // Failed flip result latches at record time, no retry.
  PneOwnFlipExec vf{};
  pne_own_flip_exec_init(&vf);
  assert(eq(pne_fg_midpoint_decide(&vf, &in_q, nullptr), "none"));
  pne_own_flip_exec_record_submit(&vf, kGen, kGenerated, 1, 4,
                                  kGameStart, kGameNum, kInterval,
                                  kLastEvent, kSubmitUs, -1);
  assert(vf.state == PNE_OWN_FLIP_LATCHED);
  assert(eq(pne_own_flip_exec_blocker(&vf), "own_flip_failed"));
  assert(eq(pne_fg_midpoint_decide(&vf, &in_q, nullptr),
            "own_flip_failed"));
  {
    const PneOwnFlipProofInput p = pne_own_flip_exec_proof(&vf);
    assert(!pne_own_flip_proven(&p));
  }
  // E. game_start != 0, executor level: game buffers 2..4,
  // generated exactly 2+3 = 5, registered = 3+1 = 4. The
  // chain closes with the range carried in the proof.
  PneOwnFlipExec e2{};
  pne_own_flip_exec_init(&e2);
  pne_own_flip_exec_record_submit(&e2, kGen, 5, 2, 4, 2, 3,
                                  kInterval, kLastEvent, kSubmitUs,
                                  0);
  assert(pne_own_flip_exec_observe(&e2, kGen, 0, 5, 2, 3,
                                    kLastEvent + kInterval / 2));
  assert(e2.state == PNE_OWN_FLIP_PRESENTED);
  assert(pne_own_flip_exec_observe(&e2, kGen, 0, 4, 2, 3,
                                    kLastEvent + kInterval));
  assert(e2.state == PNE_OWN_FLIP_DONE);
  {
    const PneOwnFlipProofInput p = pne_own_flip_exec_proof(&e2);
    assert(p.game_start == 2 && p.game_num == 3);
    assert(eq(pne_own_flip_proof_blocker(&p), "none"));
    assert(pne_own_flip_proven(&p));
    assert(eq(pne_own_flip_exec_blocker(&e2), "none"));
  }
  // Same range, generated index inside it: a game buffer
  // presenting at the midpoint is not a generated present.
  PneOwnFlipExec e3{};
  pne_own_flip_exec_init(&e3);
  pne_own_flip_exec_record_submit(&e3, kGen, 4, 2, 4, 2, 3,
                                  kInterval, kLastEvent, kSubmitUs,
                                  0);
  assert(pne_own_flip_exec_observe(&e3, kGen, 0, 4, 2, 3,
                                    kLastEvent + kInterval / 2));
  assert(pne_own_flip_exec_observe(&e3, kGen, 0, 3, 2, 3,
                                    kLastEvent + kInterval));
  assert(e3.state == PNE_OWN_FLIP_DONE);
  assert(eq(pne_own_flip_exec_blocker(&e3),
            "own_flip_surface_invalid"));
  {
    const PneOwnFlipProofInput p = pne_own_flip_exec_proof(&e3);
    assert(!pne_own_flip_proven(&p));
  }
  // F. Timeout with a failed status: no latch before the
  // deadline, latch once the clock is past it, in both
  // SUBMITTED (present timeout) and PRESENTED (fallback
  // timeout). A failed status never strands the executor.
  PneOwnFlipExec e4{};
  pne_own_flip_exec_init(&e4);
  pne_own_flip_exec_record_submit(&e4, kGen, kGenerated, 1, 4,
                                  kGameStart, kGameNum, kInterval,
                                  kLastEvent, kSubmitUs, 0);
  assert(!pne_own_flip_exec_observe(&e4, kGen, -1, 2, kGameStart,
                                     kGameNum, kSubmitUs + 1000));
  assert(e4.state == PNE_OWN_FLIP_SUBMITTED);
  assert(pne_own_flip_exec_observe(&e4, kGen, -1, 2, kGameStart,
                                    kGameNum,
                                    kLastEvent + 4 * kInterval));
  assert(e4.state == PNE_OWN_FLIP_LATCHED);
  assert(eq(pne_own_flip_exec_blocker(&e4),
            "own_flip_present_timeout"));
  PneOwnFlipExec e5{};
  pne_own_flip_exec_init(&e5);
  pne_own_flip_exec_record_submit(&e5, kGen, kGenerated, 1, 4,
                                  kGameStart, kGameNum, kInterval,
                                  kLastEvent, kSubmitUs, 0);
  assert(pne_own_flip_exec_observe(&e5, kGen, 0, kGenerated,
                                    kGameStart, kGameNum,
                                    kLastEvent + kInterval / 2));
  assert(e5.state == PNE_OWN_FLIP_PRESENTED);
  assert(!pne_own_flip_exec_observe(&e5, kGen, -1, 2, kGameStart,
                                     kGameNum,
                                     kLastEvent + kInterval / 2 +
                                         1000));
  assert(e5.state == PNE_OWN_FLIP_PRESENTED);
  assert(pne_own_flip_exec_observe(&e5, kGen, -1, 2, kGameStart,
                                    kGameNum,
                                    kLastEvent + 4 * kInterval));
  assert(e5.state == PNE_OWN_FLIP_LATCHED);
  assert(eq(pne_own_flip_exec_blocker(&e5),
            "own_flip_fallback_timeout"));
  return 0;
}
