#pragma once
#include <stdint.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif
// FG synthesis wiring gate: the seam between the own-flip
// executor in main.c and the host synthesis executor
// (frame_generator_executor_execute -> a2r10_synthesize_blocks,
// reached through nr_runtime_bridge). Before this wiring the
// own-flip attempt only ever submitted a raw byte copy of the
// displayed buffer: a valid own-flip/pacing proof frame, but
// never a generated frame, and nothing in main.c called the
// synthesis executor at all.
//
// Fail-closed by construction:
// - Synthesis is opt-in: its own exact-token file (absent by
//   default, test override) or, since 0.22, the menu Frame
//   Gen x2/auto mode resolved in main.c
//   (pne_fg_opt_ins_resolve; Off disarms again). Enabling
//   synthesis must never turn a blocked synthesis into a
//   raw copy presented as generated: raw content is only
//   the labelled stage-1/midpoint proof frame with
//   may_present_generated=0, and after the stage-1 proof a
//   blocked synthesis arms nothing.
// - may_present_generated is decided by the presentation
//   gate in the executor, not here: midpoint mode never
//   authorizes it; substitute mode authorizes arming the
//   synthesized frame only with the complete executed
//   substitution proof (stage-1 raw-copy proof) plus every
//   evidence below. This gate decides whether synthesis may
//   run into the owned generated surface, per mode: midpoint
//   requires own-flip + midpoint pacing + fallback proofs;
//   substitute requires the executed substitution + real-
//   flip-after + substitute pacing + fallback proofs (the
//   midpoint proofs are not demanded of a queue that never
//   drains, and vice versa). pending==0 / gpu_pending==0 at
//   the submit instant remain the midpoint planner /
//   executor-decide requirements in own_flip_*.h, untouched.
// - The synthesis is logical row-major A2R10G10B10
//   (frame_generator_presentation.h). Device evidence is a
//   tiled surface (tilingMode 0, 3840x2160 pitch 3840,
//   fmt 0x88000000), and block matching samples spatial
//   neighbours, so running it directly on tiled storage would
//   synthesize from scrambled neighbours. A tiled surface may
//   synthesize only through the bridge de-tile/re-tile path
//   (display_detile_frame/display_retile_frame, the same
//   layout offsets the bubble draws through) and only with
//   the base/Neo layout proven for this surface; tiled
//   without that proof blocks here with
//   fg_synthesis_tiled_surface_unproven, before any pixel is
//   read. The measured cost must include de-tile/re-tile.
// - Every proof the presentation gate requires must be
//   supplied as evidence, never assumed: scanout identity,
//   layout, coherent two-frame capture, an authorized FG
//   decision, executed own-flip + midpoint pacing + plain-
//   flip fallback proofs, stable cadence, and a calibrated
//   synthesis cost measured on the console (0 = uncalibrated).
//   Host-measured cost (2026-12-12, shared VM, -O2, gradient
//   pair, after the integer/coarse-to-fine optimization):
//   block synthesis ~10 ms at 1920x1080 and ~39 ms at
//   3840x2160 with an exact predictor, ~15 ms / ~67 ms with
//   a wrong predictor -- inside a 16.7 ms budget at 1080p on
//   this host, over it at 4K, and the PS4 CPU is weaker.
//   Host numbers are never fed in as synthesis_cost_us; only
//   a console measurement calibrates this gate. See
//   docs/NEURAL_EVIDENCE_GATES.md
//   ("FG synthesis wiring") for exactly what must be measured
//   on device before this opt-in can close.

#define PNE_FG_SYNTHESIS_OPT_IN_TOKEN "fg_synthesis_opt_in=1"
// A2R10G10B10 pixel format (display_overlay.h evidence).
#define PNE_FG_SYNTHESIS_FORMAT_A2R10 0x88000000u
// Cadence bounds mirror the own-flip planner / host executor:
// >= 30 intervals, jitter within 1/8 of the interval and
// <= 2000 us.
#define PNE_FG_SYNTHESIS_MIN_CADENCE_INTERVALS 30u
#define PNE_FG_SYNTHESIS_MAX_CADENCE_JITTER_US 2000ull
// Geometry bounds mirror display_surface_qualified: a
// surface outside them can never present, so synthesizing
// (or calibrating) on it only burns the bounded attempts --
// and an unbounded pitch/height pair overflowed the byte
// extents the alias checks downstream rely on.
#define PNE_FG_SYNTHESIS_MIN_SIDE 64u
#define PNE_FG_SYNTHESIS_MAX_WIDTH 7680u
#define PNE_FG_SYNTHESIS_MAX_HEIGHT 4320u
#define PNE_FG_SYNTHESIS_MAX_PITCH 8192u
static inline int pne_fg_synthesis_geometry_ok(
    uint32_t width, uint32_t height, uint32_t pitch,
    int32_t tiling_mode) {
  return width >= PNE_FG_SYNTHESIS_MIN_SIDE &&
         width <= PNE_FG_SYNTHESIS_MAX_WIDTH &&
         height >= PNE_FG_SYNTHESIS_MIN_SIDE &&
         height <= PNE_FG_SYNTHESIS_MAX_HEIGHT &&
         pitch >= width && pitch <= PNE_FG_SYNTHESIS_MAX_PITCH &&
         (tiling_mode != 0 || pitch % 128u == 0);
}

// Exact token only, optional single trailing newline. Any
// other content is not opt-in (same rule as own-flip).
static inline int pne_fg_synthesis_opt_in_parse(const char* text,
                                                uint32_t length) {
  if (!text || !length) return 0;
  const uint32_t token_len =
      (uint32_t)(sizeof(PNE_FG_SYNTHESIS_OPT_IN_TOKEN) - 1);
  if (length == token_len + 1 && text[token_len] == '\n')
    length = token_len;
  if (length != token_len) return 0;
  return memcmp(text, PNE_FG_SYNTHESIS_OPT_IN_TOKEN,
                token_len) == 0;
}

// Evidence for one synthesis attempt. Every int is a proof
// claim the caller must have actually established; zero is
// the honest default for anything not yet proven on device.
typedef struct PneFgSynthesisGateInput {
  int opt_in;               // exact-token file present
  int32_t pixel_format;     // must be A2R10G10B10
  int32_t tiling_mode;      // must be 1 (linear); 0 = tiled
  uint32_t width;
  uint32_t height;
  uint32_t pitch;           // pixels, >= width
  int previous_present;     // distinct previous buffer exists
  int pixels_coherent;      // coherent two-frame capture proven
  int identity_proven;      // scanout identity proven
  int layout_proven;        // base/Neo layout proven
  int decision_authorized;  // frame_generator_evaluate said yes
  int own_flip_proven;      // executed own flip proven
  int pacing_proven;        // pacing proven (per mode)
  int fallback_proven;      // plain-flip fallback proven
  int mode_substitute;      // 0 midpoint, 1 substitute-next-flip
  int substitute_opt_in;
  int substitute_executed_proven;   // stage-1 proof closed
  int substitute_real_flip_after_proven;
  uint32_t cadence_intervals;
  uint64_t cadence_jitter_us;
  uint64_t interval_us;
  uint64_t now_us;
  uint64_t submit_by_us;    // synthesis must finish by here
  uint64_t synthesis_cost_us;  // console-measured; 0 = unknown
} PneFgSynthesisGateInput;

// "none" only when synthesis may run into the generated
// surface. This never authorizes presenting the result.
static inline const char* pne_fg_synthesis_gate_blocker(
    const PneFgSynthesisGateInput* in) {
  if (!in) return "fg_synthesis_input_missing";
  if (!in->opt_in) return "fg_synthesis_opt_in_missing";
  if ((uint32_t)in->pixel_format !=
      PNE_FG_SYNTHESIS_FORMAT_A2R10)
    return "fg_synthesis_format_unqualified";
  if (in->tiling_mode != 1 && in->tiling_mode != 0)
    return "fg_synthesis_tiled_surface_unproven";
  if (in->tiling_mode == 0 && !in->layout_proven)
    return "fg_synthesis_tiled_surface_unproven";
  if (!pne_fg_synthesis_geometry_ok(in->width, in->height,
                                    in->pitch, in->tiling_mode))
    return "fg_synthesis_geometry_invalid";
  if (!in->previous_present)
    return "fg_synthesis_previous_frame_missing";
  if (!in->identity_proven || !in->layout_proven)
    return "fg_synthesis_identity_unproven";
  if (!in->pixels_coherent)
    return "fg_synthesis_pixels_unproven";
  if (!in->decision_authorized)
    return "fg_synthesis_decision_unproven";
  if (in->mode_substitute) {
    // Half of a <25 ms interval cannot land on a vsync
    // (fg_substitute_flip.h arm gate): synthesizing for a
    // slot that can never arm only burns bounded attempts.
    if (in->interval_us && in->interval_us < 25000ull)
      return "fg_substitute_interval_too_short";
    if (!in->substitute_opt_in)
      return "fg_synthesis_substitute_opt_in_missing";
    if (!in->substitute_executed_proven ||
        !in->substitute_real_flip_after_proven)
      return "fg_synthesis_substitute_unproven";
  } else if (!in->own_flip_proven) {
    return "fg_synthesis_own_flip_unproven";
  }
  if (!in->pacing_proven)
    return "fg_synthesis_pacing_unproven";
  if (!in->fallback_proven)
    return "fg_synthesis_fallback_unproven";
  if (!in->interval_us ||
      in->cadence_intervals <
          PNE_FG_SYNTHESIS_MIN_CADENCE_INTERVALS ||
      in->cadence_jitter_us > in->interval_us / 8 ||
      in->cadence_jitter_us >
          PNE_FG_SYNTHESIS_MAX_CADENCE_JITTER_US)
    return "fg_synthesis_cadence_unstable";
  if (!in->synthesis_cost_us)
    return "fg_synthesis_cost_unproven";
  // Half-interval budget, named separately from the deadline:
  // synthesis must finish inside half the frame interval or
  // the generated frame cannot hold its slot (midpoint or
  // substitute). A console-measured cost over budget -- the
  // expected 3840x2160 CPU result -- blocks here by name
  // instead of masquerading as a missed deadline.
  if (in->synthesis_cost_us > in->interval_us / 2)
    return "fg_synthesis_cost_over_budget";
  if (!in->now_us || !in->submit_by_us ||
      in->now_us > in->submit_by_us ||
      in->synthesis_cost_us > in->submit_by_us - in->now_us)
    return "fg_synthesis_deadline_missed";
  return "none";
}
// Console-cost verdict alone, for the fg_stage log line:
// cost is console-measured only (0 = uncalibrated); host
// numbers are never fed in. Budget is half the interval.
static inline const char* pne_fg_synthesis_cost_blocker(
    uint64_t synthesis_cost_us, uint64_t interval_us) {
  if (!synthesis_cost_us) return "fg_synthesis_cost_unproven";
  if (!interval_us || synthesis_cost_us > interval_us / 2)
    return "fg_synthesis_cost_over_budget";
  return "none";
}

// Stage-2 (synthesized substitute) readiness for klog, in
// proof order: stage 1 is the executed raw-copy substitution
// proof (queue order/pacing only, never generated content);
// stage 2 additionally needs both opt-ins and a synthesis
// gate verdict of "none". Anything else names the first
// missing proof; this never authorizes presenting.
static inline const char* pne_fg_stage2_blocker(
    int stage1_proven, int substitute_opt_in,
    int synthesis_opt_in, const char* synthesis_blocker) {
  if (!substitute_opt_in)
    return "fg_substitute_opt_in_missing";
  if (!stage1_proven) return "fg_stage2_waiting_stage1_proof";
  if (!synthesis_opt_in) return "fg_synthesis_opt_in_missing";
  if (!synthesis_blocker) return "fg_synthesis_input_missing";
  return synthesis_blocker;
}

// FG evaluation independence (root cause, a600648 klog):
// the substitute/own-flip arm, surface preparation, opt-in
// reads and fg_stage log used to run only after the bubble
// gate was ready AND the DLSZIKA export verification had
// finished, so on a title whose bubble never proved
// (scanout_timing_unproven) FG never evaluated at all --
// opt-ins were not even read, no surface was prepared, and
// may_present_generated=0 named no FG blocker. FG is an
// independent plugin path: neither the bubble/overlay gate
// nor the neural export verdict is an FG proof, and neither
// may gate FG evaluation. The only entry condition is an FG
// opt-in (substitute or own-flip); every presentation gate
// downstream is unchanged.
static inline int pne_fg_evaluation_allowed(
    int substitute_opt_in, int own_flip_opt_in) {
  return substitute_opt_in == 1 || own_flip_opt_in == 1;
}

// No-present cost calibration: the synthesis gate requires a
// console-measured cost, but synthesis itself was the only
// way to measure it and the gate blocked synthesis first --
// a circular gate no device run could ever close. One
// calibration run breaks it honestly: after the stage-1
// raw-copy proof, behind both opt-ins, synthesis runs once
// into the owned surface and the content is discarded (never
// armed, never presented, may_present_generated stays 0);
// only the measured time is kept. One shot per load.
static inline const char* pne_fg_calibration_blocker(
    int substitute_opt_in, int synthesis_opt_in,
    int stage1_proven, int already_calibrated, uint32_t width,
    uint32_t height, uint32_t pitch, int32_t tiling_mode,
    int layout_proven) {
  if (!substitute_opt_in)
    return "fg_substitute_opt_in_missing";
  if (!synthesis_opt_in) return "fg_synthesis_opt_in_missing";
  if (!stage1_proven) return "fg_stage2_waiting_stage1_proof";
  if (already_calibrated) return "fg_cost_already_calibrated";
  if (!pne_fg_synthesis_geometry_ok(width, height, pitch,
                                    tiling_mode))
    return "fg_synthesis_geometry_invalid";
  // Calibration must time the exact work synthesis will run:
  // on tiled storage that is de-tile + synthesis + re-tile
  // through the proven layout. Timing raw tiled block
  // matching (the old calibration) measured scrambled-
  // neighbour work the gate never budgets, so its cost could
  // never feed the gate; without a proven layout there is
  // nothing honest to calibrate yet.
  if (tiling_mode != 1 && tiling_mode != 0)
    return "fg_synthesis_tiled_surface_unproven";
  if (tiling_mode == 0 && !layout_proven)
    return "fg_synthesis_tiled_surface_unproven";
  return "none";
}
// A calibration feeds the gate only when it timed the exact
// synthesis path: linear row-major, or tiled de-tile +
// synthesis + re-tile through the proven layout. Anything
// else (raw tiled timing, unproven layout) is log evidence
// only and must not budget synthesis.
static inline uint64_t pne_fg_calibrated_cost_us(
    uint64_t measured_us, int32_t tiling_mode,
    int layout_proven) {
  if (tiling_mode == 1) return measured_us;
  if (tiling_mode == 0 && layout_proven) return measured_us;
  return 0;
}

// Opt-in re-read discipline: the exact-token files used to be
// read once per load, so creating them after plugin load (the
// documented device-run order can race the load) left FG off
// until a reload and klog named no reason. While an opt-in is
// off it is re-read at most once per second on the flip
// thread; once on it latches for the load (turning a proof
// path off mid-attempt by deleting a file is not a supported
// transition). Pure timing decision, host-tested.
#define PNE_FG_OPT_IN_REREAD_US 1000000ull
static inline int pne_fg_opt_in_reread_due(int current_opt_in,
                                           uint64_t last_read_us,
                                           uint64_t now_us) {
  if (current_opt_in == 1) return 0;
  if (!last_read_us) return 1;
  return now_us >= last_read_us &&
         now_us - last_read_us >= PNE_FG_OPT_IN_REREAD_US;
}

// Effective opt-ins (0.22 menu wiring): the exact-token files
// latch for the load (test override), but the menu Frame Gen
// mode is recomputed on every refresh, so switching the menu
// to Off genuinely disarms the config-derived opt-ins instead
// of the first x2/auto read latching FG on for the load (the
// stage-1 substitute arm and the midpoint planner do not
// re-check the config mode, so a latched opt-in presented
// after opt-out). x2 arms synthesis+substitute+own-flip
// midpoint; auto arms all three too (0.25 product decision:
// Automatic with a proven zero-pending window must be able
// to take the own-flip midpoint path, while a never-zero
// queue takes substitute -- the evidence gates, not the
// opt-in, decide which; arming own_flip relaxes no gate:
// planner/executor still require stable submit cadence,
// pending==0 at the submit instant and a qualified surface).
// Any other mode arms
// nothing from config. File opt-ins stay latched by design:
// they are the explicit test override, removed by reload.
typedef struct PneFgOptInSet {
  int own_flip;
  int synthesis;
  int substitute;
} PneFgOptInSet;
static inline PneFgOptInSet pne_fg_opt_ins_resolve(
    int file_own_flip, int file_synthesis, int file_substitute,
    int config_mode) {
  PneFgOptInSet out;
  out.own_flip = file_own_flip == 1 || config_mode == 1 ||
                 config_mode == 2;
  out.synthesis = file_synthesis == 1 || config_mode == 1 ||
                  config_mode == 2;
  out.substitute = file_substitute == 1 || config_mode == 1 ||
                   config_mode == 2;
  return out;
}

// Calibration attempt accounting: only a run that actually
// measured (or failed inside the timed synthesis) may burn
// one of the bounded attempts. Pre-measurement blockers --
// layout not locked yet (scoring is throttled to every 15th
// flip, so 8 attempts burn in ~8 flips, before the next
// layout score), scratch/detile/retile/clock/input -- are
// transient evidence gaps; counting them made the cost gate
// permanently uncalibrated for the load even after the
// layout locked. The caller still logs every attempt with
// its exact blocker and retries on a later pair.
static inline int pne_fg_calibration_attempt_counts(
    const char* blocker) {
  if (!blocker) return 0;
  return strcmp(blocker, "none") == 0 ||
         (strcmp(blocker, "fg_substitute_opt_in_missing") != 0 &&
          strcmp(blocker, "fg_synthesis_opt_in_missing") != 0 &&
          strcmp(blocker, "fg_stage2_waiting_stage1_proof") != 0 &&
          strcmp(blocker, "fg_cost_already_calibrated") != 0 &&
          strcmp(blocker, "fg_synthesis_cost_unproven") != 0 &&
             strcmp(blocker,
                    "fg_synthesis_tiled_surface_unproven") != 0 &&
             strcmp(blocker,
                    "fg_synthesis_scratch_unavailable") != 0 &&
             strcmp(blocker, "fg_synthesis_detile_failed") != 0 &&
             strcmp(blocker, "fg_synthesis_retile_failed") != 0 &&
             strcmp(blocker, "fg_synthesis_input_missing") != 0 &&
             strcmp(blocker,
                    "fg_synthesis_previous_frame_missing") != 0 &&
             strcmp(blocker,
                    "fg_synthesis_geometry_invalid") != 0);
}

// FG decision evidence (replaces the honest-but-permanent 0
// main.c used to pass): frame_generator_evaluate needs camera
// motion metadata this seam never has, so its confidence gate
// was unreachable by construction. The decision here is built
// only from evidence actually held: the menu FG mode is not
// Off (config), both opt-ins, stable cadence, a calibrated
// cost inside the half-interval budget, and the calibration
// run's block-match ratio (matched/total) as the motion
// confidence sample -- blocks that could not match credibly
// already fall back to the global blend in synthesis, and a
// pair whose calibration mostly fell back must not generate.
// Auto is stricter than explicit 2x, mirroring
// frame_generator.h confidence floors (0.75 / 0.60).
#define PNE_FG_DECISION_MIN_MATCHED_PERMILLE_X2 600u
#define PNE_FG_DECISION_MIN_MATCHED_PERMILLE_AUTO 750u
typedef struct PneFgDecisionInput {
  int config_mode;  // 0 off, 1 x2, 2 automatic (menu)
  int substitute_opt_in;
  int synthesis_opt_in;
  uint32_t cadence_intervals;
  uint64_t cadence_jitter_us;
  uint64_t interval_us;
  uint64_t synthesis_cost_us;  // calibrated, 0 = unknown
  uint32_t calibration_blocks_total;
  uint32_t calibration_blocks_matched;
} PneFgDecisionInput;
static inline const char* pne_fg_decision_blocker(
    const PneFgDecisionInput* in) {
  if (!in) return "fg_decision_input_missing";
  if (in->config_mode != 1 && in->config_mode != 2)
    return "fg_decision_mode_off";
  if (!in->substitute_opt_in)
    return "fg_substitute_opt_in_missing";
  if (!in->synthesis_opt_in)
    return "fg_synthesis_opt_in_missing";
  if (!in->interval_us ||
      in->cadence_intervals <
          PNE_FG_SYNTHESIS_MIN_CADENCE_INTERVALS ||
      in->cadence_jitter_us > in->interval_us / 8 ||
      in->cadence_jitter_us >
          PNE_FG_SYNTHESIS_MAX_CADENCE_JITTER_US)
    return "fg_synthesis_cadence_unstable";
  // This decision authorizes substitute presentation only:
  // half of a <25 ms interval cannot land on a vsync, so a
  // 60 fps title must name that here instead of authorizing
  // synthesis attempts the arm gate then always rejects.
  if (in->interval_us < 25000ull)
    return "fg_substitute_interval_too_short";
  if (!in->synthesis_cost_us)
    return "fg_synthesis_cost_unproven";
  if (in->synthesis_cost_us > in->interval_us / 2)
    return "fg_synthesis_cost_over_budget";
  if (!in->calibration_blocks_total ||
      in->calibration_blocks_matched >
          in->calibration_blocks_total)
    return "fg_decision_motion_unproven";
  const uint64_t matched_permille =
      (uint64_t)in->calibration_blocks_matched * 1000u /
      in->calibration_blocks_total;
  const uint32_t floor =
      in->config_mode == 2
          ? PNE_FG_DECISION_MIN_MATCHED_PERMILLE_AUTO
          : PNE_FG_DECISION_MIN_MATCHED_PERMILLE_X2;
  if (matched_permille < floor)
    return "fg_decision_motion_unproven";
  return "none";
}
static inline int pne_fg_decision_authorized(
    const PneFgDecisionInput* in) {
  const char* b = pne_fg_decision_blocker(in);
  return b[0] == 'n' && b[1] == 'o' && b[2] == 'n' &&
         b[3] == 'e';
}
#ifdef __cplusplus
}
#endif
