#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif

// Read-only sceVideoOutGetFlipStatus identity probe: pure
// gate/correlation/log-format logic shared by plugin main.c
// (C) and the host test. Device sequence 2026-12-10 (build
// 8e79b8e) correlated currentBuffer with the submitted index
// in 29/30 consecutive samples (0/1/2 rotation, pending=3,
// one one-step lag); that capture had disp_num=0, so
// registration/layout/coherency remain unproven. No
// display-buffer read or write derives from this probe; the
// bubble stays gated (DISPLAY_IDENTITY_UNPROVEN).

// Sampling cadence over gate-passing flips: a consecutive
// burst first (true sequence: submitted index rotation vs
// currentBuffer, flipArg lag), then sparse. The sparse stride
// is 61, not 60: with the evidenced 3 rotating buffers a
// 60-stride aliases (60 % 3 == 0, always the same submitted
// index), while 61 walks the phase. The counter lives in
// main.c and must only be touched after the gate below
// passes, so a gated/probe-off flip does zero probe work
// (the submit hook is a pure passthrough then).
#define PNE_FLIP_STATUS_BURST_FLIPS 90u
#define PNE_FLIP_STATUS_SAMPLE_EVERY 61u

typedef struct PneFlipStatusSample {
  int32_t status_result;
  uint32_t submitted_index;
  uint32_t flip_mode;
  int64_t flip_arg;
  int32_t disp_start;
  int32_t disp_num;
  uint64_t disp_generation;
  int32_t current_buffer;
  uint64_t status_num;
  int64_t status_flip_arg;
  int32_t num_flip_pending;
  int32_t num_gpu_flip_pending;
} PneFlipStatusSample;

// Explicit probe gate: probe opt-in only (Up+X toggle or
// recording chord), the game's flip succeeded, the flip's
// own videoOutHandle is non-zero, the submitted index is
// inside the captured registration when one matches that
// handle (registration missed before lazy hook install is
// logged as disp_num=0, never invented), and GetFlipStatus
// resolved. Anything else: no counter, no call, no log.
static inline int pne_flip_status_probe_gate(int probe_enabled,
                                             int32_t flip_result,
                                             int handle_ok,
                                             int index_ok,
                                             int resolved) {
  return probe_enabled && flip_result == 0 && handle_ok && index_ok &&
         resolved;
}

static inline int pne_flip_status_probe_due(uint32_t counter) {
  return counter < PNE_FLIP_STATUS_BURST_FLIPS ||
         (counter % PNE_FLIP_STATUS_SAMPLE_EVERY) == 0;
}

// Correlation classifiers for the log line only. A failed
// status call classifies as no correlation at all, even if
// the zeroed struct happens to equal the submitted values.
static inline int pne_flip_status_current_in_range(
    const PneFlipStatusSample* s) {
  if (!s || s->status_result != 0 || s->disp_num <= 0) return 0;
  const int64_t current = s->current_buffer;
  const int64_t start = s->disp_start;
  return current >= start && current < start + s->disp_num;
}

static inline int pne_flip_status_current_eq_submitted(
    const PneFlipStatusSample* s) {
  return s && s->status_result == 0 &&
         (int64_t)s->current_buffer == (int64_t)s->submitted_index;
}

static inline int pne_flip_status_arg_eq_submitted(
    const PneFlipStatusSample* s) {
  return s && s->status_result == 0 &&
         s->status_flip_arg == s->flip_arg;
}

// Identity verdict over a sample sequence. Device
// 2026-12-10 (8e79b8e): current==submitted in 29/30 samples,
// indices rotating 0/1/2, pending=3, disp_num=0. That proves
// index identity at submit time only. It does NOT prove a
// writable bubble target: lazy hooks missed
// sceVideoOutRegisterBuffers, so no buffer pointers/attr are
// captured (disp_num=0), and pending=3 means the submitted
// buffer is queued, not necessarily on scanout when a CPU
// write would land. Bubble stays gated until registration
// pointers AND scanout timing are both evidenced.
#define PNE_FLIP_IDENTITY_MIN_SAMPLES 30u
typedef struct PneFlipIdentity {
  uint32_t total;
  uint32_t matches;
  uint32_t failures;
  uint32_t submitted_mask;  // indices < 32 seen
  int32_t max_pending;
  int32_t disp_num;  // last sample's registration size
  uint64_t disp_generation;
  // Recent-window ring (last PNE_FLIP_IDENTITY_MIN_SAMPLES):
  // device 2026-12-10 (1f741ae) matched 19/30 during the
  // start transition then 60/60 steady-state, so cumulative
  // 79/90 hid proven steady identity. Verdict uses window.
  uint32_t window_submitted[PNE_FLIP_IDENTITY_MIN_SAMPLES];
  uint8_t window_match[PNE_FLIP_IDENTITY_MIN_SAMPLES];
  uint8_t window_failure[PNE_FLIP_IDENTITY_MIN_SAMPLES];
  uint32_t window_count;
  uint32_t window_head;
} PneFlipIdentity;

// Identity match for one sample. With a captured
// registration the match is the exact queue-depth identity
//   current == start + (submitted_rel - num_flip_pending)
//              mod disp_num
// evidenced on device 2026-12-14 (0.23, klog35): 106/106
// samples satisfy it (pending=3 -> current==submitted,
// pending=2 -> current==submitted+1 mod 3, pending=1 ->
// current==submitted-1). The previous lag-0-or-1 heuristic
// rejected every pending=2 sample as a non-match, so any
// 30-sample window containing >=2 of them fell below the
// 95% verdict (window 27/30, failures=0) and the bubble
// gate never stayed ready on a title whose queue depth
// oscillates 2<->3. The identity is invariant under a
// scanout advance between submit and status read (current
// and pending move together), and a shifted status
// numbering satisfies it for no pending value, so this is
// stricter than the heuristic, not a relaxation: window,
// 95%, >=2 distinct submitted and no-failure rules are
// unchanged, out-of-range current/submitted never match,
// and pending outside [0, disp_num] never matches. With
// no captured registration (disp_num<=0) the modulus is
// unknown, so only exact equality matches (2026-12-10
// evidence); that path can never authorize a draw, which
// separately requires the registration.
static inline int pne_flip_identity_sample_matches(
    const PneFlipStatusSample* s) {
  if (!s || s->status_result != 0) return 0;
  if (s->disp_num <= 0)
    return pne_flip_status_current_eq_submitted(s);
  if (s->disp_num < 2 || !pne_flip_status_current_in_range(s) ||
      s->num_flip_pending < 0 ||
      s->num_flip_pending > s->disp_num)
    return 0;
  const int64_t rel =
      (int64_t)s->submitted_index - (int64_t)s->disp_start;
  if (rel < 0 || rel >= s->disp_num) return 0;
  int64_t predicted =
      (rel - (int64_t)s->num_flip_pending) % s->disp_num;
  if (predicted < 0) predicted += s->disp_num;
  return (int64_t)s->current_buffer ==
         (int64_t)s->disp_start + predicted;
}

static inline void pne_flip_identity_add(PneFlipIdentity* id,
                                         const PneFlipStatusSample* s) {
  if (!id || !s) return;
  if (id->total > 0 && s->disp_generation != id->disp_generation)
    *id = (PneFlipIdentity){0};
  id->disp_generation = s->disp_generation;
  ++id->total;
  if (s->status_result != 0) ++id->failures;
  else if (pne_flip_identity_sample_matches(s)) ++id->matches;
  if (s->submitted_index < 32u)
    id->submitted_mask |= 1u << s->submitted_index;
  if (s->num_flip_pending > id->max_pending)
    id->max_pending = s->num_flip_pending;
  id->disp_num = s->disp_num;
  id->window_submitted[id->window_head] = s->submitted_index;
  id->window_match[id->window_head] =
      pne_flip_identity_sample_matches(s) ? 1 : 0;
  id->window_failure[id->window_head] =
      s->status_result != 0 ? 1 : 0;
  id->window_head =
      (id->window_head + 1) % PNE_FLIP_IDENTITY_MIN_SAMPLES;
  if (id->window_count < PNE_FLIP_IDENTITY_MIN_SAMPLES)
    ++id->window_count;
}

static inline uint32_t pne_flip_identity_window_matches(
    const PneFlipIdentity* id) {
  if (!id) return 0;
  uint32_t matches = 0;
  for (uint32_t i = 0; i < id->window_count; ++i)
    matches += id->window_match[i];
  return matches;
}

static inline int pne_flip_identity_index_proven(
    const PneFlipIdentity* id) {
  if (!id || id->window_count < PNE_FLIP_IDENTITY_MIN_SAMPLES)
    return 0;
  // >=95% identity match over the recent window (exact
  // queue-depth identity, see pne_flip_identity_sample_matches)
  // over >=2 distinct submitted indices, no status failure
  // in window: a constant index proves nothing, and early
  // transition lag neither proves nor permanently blocks.
  uint32_t distinct_mask = 0, matches = 0;
  for (uint32_t i = 0; i < id->window_count; ++i) {
    if (id->window_failure[i]) return 0;
    matches += id->window_match[i];
    if (id->window_submitted[i] < 32u)
      distinct_mask |= 1u << id->window_submitted[i];
  }
  uint32_t distinct = 0;
  for (uint32_t m = distinct_mask; m; m >>= 1)
    distinct += m & 1u;
  return distinct >= 2 &&
         matches * 20u >= id->window_count * 19u;
}

// Exact bubble blocker name for klog; never "ready" here:
// registration pointers and scanout timing are separate
// evidence this probe cannot supply.
static inline const char* pne_flip_identity_bubble_blocker(
    const PneFlipIdentity* id) {
  if (!pne_flip_identity_index_proven(id))
    return "index_identity_unproven";
  if (!id || id->disp_num <= 0) return "registration_missing";
  return "scanout_timing_unproven";
}

// Display registration capture (sceVideoOutRegisterBuffers
// hook installed at plugin_load, registration bookkeeping
// only: no display-buffer read/write, no flip hook). A
// registration is retained only when it is coherent enough
// to name a layout: successful result, non-zero handle,
// bounded count, no null addresses, attribute present with
// positive width/height and pitch covering the width.
// Anything else is logged and not stored (fail-closed); the
// previous registration, if any, is left untouched and the
// log says stored=0 so stale state is never claimed fresh.
#define PNE_DISPLAY_REGISTRATION_MAX_BUFFERS 16
static inline int pne_display_registration_valid(
    int32_t result, int32_t handle, int32_t start, int32_t num,
    uint32_t nulls, int attr_present, uint32_t width,
    uint32_t height, uint32_t pitch) {
  return result == 0 && handle != 0 && start >= 0 && num > 0 &&
         num <= PNE_DISPLAY_REGISTRATION_MAX_BUFFERS &&
         nulls == 0 && attr_present && width > 0 && height > 0 &&
         pitch >= width;
}

// Adapter qualification (item 1): stricter than retention.
// The display adapter is qualified only for a stored,
// coherent registration whose format/tiling/geometry the
// overlay/enhance paths actually implement: A2R10G10B10
// (0x88000000) or A8R8G8B8 (0x80000000), tiling 0 (tile,
// pitch a multiple of the 128px tiled alignment) or 1
// (linear), bounded geometry, index range inside the
// retained table. Anything else fails closed with a named
// blocker; registration alone never qualifies an unknown
// layout. Pure logic: main.c feeds the hook's exact fields.
static inline const char* pne_adapter_blocker(
    int32_t result, int32_t handle, int32_t start, int32_t num,
    uint32_t nulls, int attr_present, int32_t pixel_format,
    int32_t tiling_mode, uint32_t width, uint32_t height,
    uint32_t pitch) {
  if (!pne_display_registration_valid(result, handle, start, num,
        nulls, attr_present, width, height, pitch))
    return "adapter_registration_invalid";
  if (start + num > PNE_DISPLAY_REGISTRATION_MAX_BUFFERS)
    return "adapter_index_range_unretained";
  if (pixel_format != (int32_t)0x88000000u &&
      pixel_format != (int32_t)0x80000000u)
    return "adapter_format_unqualified";
  if (tiling_mode != 0 && tiling_mode != 1)
    return "adapter_tiling_unqualified";
  if (tiling_mode == 0 && (pitch % 128u) != 0)
    return "adapter_tiled_pitch_unaligned";
  if (width > 7680u || height > 4320u || pitch > 16384u)
    return "adapter_geometry_unbounded";
  return "none";
}
static inline int pne_adapter_qualified(
    int32_t result, int32_t handle, int32_t start, int32_t num,
    uint32_t nulls, int attr_present, int32_t pixel_format,
    int32_t tiling_mode, uint32_t width, uint32_t height,
    uint32_t pitch) {
  return pne_adapter_blocker(result, handle, start, num, nulls,
      attr_present, pixel_format, tiling_mode, width, height,
      pitch)[0] == 'n';
}

typedef struct PneDisplayRegistrationLog {
  int32_t result;
  int stored;
  int32_t handle;
  int32_t start;
  int32_t num;
  uint32_t nulls;
  int32_t pixel_format;
  int32_t tiling_mode;
  int32_t aspect_ratio;
  uint32_t width;
  uint32_t height;
  uint32_t pitch;
  uint32_t option;
  uint64_t generation;
  int adapter_qualified;
  const char* adapter_blocker;
} PneDisplayRegistrationLog;

// One klog line per registration attempt. Addresses are
// never logged. stored=1 moves the bubble blocker only to
// scanout_timing_unproven -- registration alone never makes
// the bubble ready.
static inline int pne_display_registration_format(
    char* buf, size_t cap, const PneDisplayRegistrationLog* r) {
  if (!buf || cap == 0 || !r) return -1;
  return snprintf(
      buf, cap,
      "display_registration result=%d stored=%d handle=%d "
      "start=%d num=%d nulls=%u fmt=%d tiling=%d aspect=%d "
      "%ux%u pitch=%u option=%u gen=%llu "
      "adapter_qualified=%d adapter_blocker=%s "
      "bubble_blocker=%s\n",
      r->result, r->stored ? 1 : 0, r->handle, r->start, r->num,
      r->nulls, r->pixel_format, r->tiling_mode, r->aspect_ratio,
      r->width, r->height, r->pitch, r->option,
      (unsigned long long)r->generation,
      r->adapter_qualified ? 1 : 0,
      r->adapter_blocker ? r->adapter_blocker : "unknown",
      r->stored ? "scanout_timing_unproven"
                : "registration_missing");
}

// One klog line per sample carrying everything needed to
// correlate offline: submitted index/mode/arg, the captured
// registration (disp_start/disp_num/generation) the index was
// validated against, and the raw status fields. Returns the
// snprintf result (>= cap means truncated), -1 on bad input.
static inline int pne_flip_status_format(
    char* buf, size_t cap, const PneFlipStatusSample* s) {
  if (!buf || cap == 0 || !s) return -1;
  return snprintf(
      buf, cap,
      "flip_status result=%d submitted=%u mode=%u arg=%lld "
      "disp_start=%d disp_num=%d gen=%llu current=%d "
      "current_in_range=%d current_eq_submitted=%d num=%llu "
      "status_arg=%lld arg_eq_submitted=%d pending=%d "
      "gpu_pending=%d\n",
      s->status_result, s->submitted_index, s->flip_mode,
      (long long)s->flip_arg, s->disp_start, s->disp_num,
      (unsigned long long)s->disp_generation, s->current_buffer,
      pne_flip_status_current_in_range(s),
      pne_flip_status_current_eq_submitted(s),
      (unsigned long long)s->status_num,
      (long long)s->status_flip_arg,
      pne_flip_status_arg_eq_submitted(s), s->num_flip_pending,
      s->num_gpu_flip_pending);
}
#ifdef __cplusplus
}
#endif
