#include "flip_status_probe.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

static PneFlipStatusSample sample() {
  PneFlipStatusSample s{};
  s.status_result = 0;
  s.submitted_index = 2;
  s.flip_mode = 1;
  s.flip_arg = 123456;
  s.disp_start = 0;
  s.disp_num = 3;
  s.disp_generation = 7;
  s.current_buffer = 2;
  s.status_num = 9001;
  s.status_flip_arg = 123456;
  s.num_flip_pending = 1;
  s.num_gpu_flip_pending = 0;
  return s;
}

int main() {
  // Gate: only probe-enabled (toggle or recording) + flip ok
  // + handle ok + index ok + resolved passes; dropping any
  // one closes it. This is the
  // condition main.c evaluates before touching the counter.
  assert(pne_flip_status_probe_gate(1, 0, 1, 1, 1));
  assert(!pne_flip_status_probe_gate(0, 0, 1, 1, 1));   // probe off
  assert(!pne_flip_status_probe_gate(1, -1, 1, 1, 1));  // flip failed
  assert(!pne_flip_status_probe_gate(1, 1, 1, 1, 1));
  assert(!pne_flip_status_probe_gate(1, 0, 0, 1, 1));   // zero handle
  assert(!pne_flip_status_probe_gate(1, 0, 1, 0, 1));   // index outside
  assert(!pne_flip_status_probe_gate(1, 0, 1, 1, 0));   // unresolved

  // Cadence: consecutive burst (sequence), then 1/61 sparse
  // (61 % 3 != 0, so sampling walks the buffer phase instead
  // of aliasing onto one submitted index).
  assert(pne_flip_status_probe_due(0));
  assert(pne_flip_status_probe_due(1));
  assert(pne_flip_status_probe_due(89));
  assert(!pne_flip_status_probe_due(90));
  assert(!pne_flip_status_probe_due(121));
  assert(pne_flip_status_probe_due(122));
  assert(pne_flip_status_probe_due(183));

  // Correlation classifiers on the evidenced shape
  // (3 buffers, start 0): current == submitted, in range.
  auto s = sample();
  assert(pne_flip_status_current_in_range(&s));
  assert(pne_flip_status_current_eq_submitted(&s));
  assert(pne_flip_status_arg_eq_submitted(&s));

  // Lagging current (previous buffer): in range, not equal.
  s.current_buffer = 1;
  s.status_flip_arg = 123455;
  assert(pne_flip_status_current_in_range(&s));
  assert(!pne_flip_status_current_eq_submitted(&s));
  assert(!pne_flip_status_arg_eq_submitted(&s));

  // Out of the registered range on both sides.
  s.current_buffer = 3;
  assert(!pne_flip_status_current_in_range(&s));
  s.current_buffer = -1;
  assert(!pne_flip_status_current_in_range(&s));

  // Non-zero start: range is [start, start+num).
  s = sample();
  s.disp_start = 5;
  s.submitted_index = 7;
  s.current_buffer = 7;
  assert(pne_flip_status_current_in_range(&s));
  assert(pne_flip_status_current_eq_submitted(&s));
  s.current_buffer = 4;
  assert(!pne_flip_status_current_in_range(&s));
  s.current_buffer = 8;
  assert(!pne_flip_status_current_in_range(&s));

  // Failed status call: no correlation claimed, even when the
  // (zeroed/untrusted) fields equal the submitted values.
  s = sample();
  s.status_result = -5;
  assert(!pne_flip_status_current_in_range(&s));
  assert(!pne_flip_status_current_eq_submitted(&s));
  assert(!pne_flip_status_arg_eq_submitted(&s));
  assert(!pne_flip_status_current_in_range(nullptr));
  assert(!pne_flip_status_current_eq_submitted(nullptr));
  assert(!pne_flip_status_arg_eq_submitted(nullptr));

  // Degenerate registration and start+num overflow guard.
  s = sample();
  s.disp_num = 0;
  assert(!pne_flip_status_current_in_range(&s));
  s.disp_start = std::numeric_limits<std::int32_t>::max() - 1;
  s.disp_num = 3;
  s.current_buffer = std::numeric_limits<std::int32_t>::max();
  assert(pne_flip_status_current_in_range(&s));

  // Rotating submitted sequence with current lagging one flip:
  // classifiers track the lag, they do not prove identity.
  for (std::uint32_t i = 0; i < 6; ++i) {
    s = sample();
    s.submitted_index = i % 3;
    s.current_buffer = static_cast<std::int32_t>((i + 2) % 3);
    assert(pne_flip_status_current_in_range(&s));
    assert(!pne_flip_status_current_eq_submitted(&s));
  }

  // Log format carries submitted + registration + status.
  s = sample();
  char line[256];
  const int n = pne_flip_status_format(line, sizeof(line), &s);
  assert(n > 0 && n < static_cast<int>(sizeof(line)));
  assert(std::strstr(line, "flip_status result=0 submitted=2 mode=1 "
                           "arg=123456 disp_start=0 disp_num=3 gen=7 "
                           "current=2 current_in_range=1 "
                           "current_eq_submitted=1 num=9001 "
                           "status_arg=123456 arg_eq_submitted=1 "
                           "pending=1 gpu_pending=0\n") == line);

  // Registration missed (lazy hooks): disp_num=0 is logged
  // honestly and claims no in-range correlation, while
  // submitted/current/arg remain correlatable offline.
  s = sample();
  s.disp_start = 0;
  s.disp_num = 0;
  s.disp_generation = 0;
  assert(!pne_flip_status_current_in_range(&s));
  assert(pne_flip_status_format(line, sizeof(line), &s) > 0);
  assert(std::strstr(line, "disp_start=0 disp_num=0 gen=0 "
                           "current=2 current_in_range=0") != nullptr);

  // Truncation is reported, bad input rejected.
  char tiny[16];
  assert(pne_flip_status_format(tiny, sizeof(tiny), &s) >=
         static_cast<int>(sizeof(tiny)));
  assert(pne_flip_status_format(nullptr, 0, &s) == -1);
  assert(pne_flip_status_format(line, sizeof(line), nullptr) == -1);

  // Device shape 2026-12-10: 29/30 current==submitted,
  // rotating 0/1/2, pending=3, disp_num=0. Index identity
  // proven; bubble blocker is the missing registration.
  {
    PneFlipIdentity id{};
    for (std::uint32_t i = 0; i < 30; ++i) {
      s = sample();
      s.disp_num = 0;
      s.submitted_index = i % 3;
      s.current_buffer = static_cast<std::int32_t>(i % 3);
      s.num_flip_pending = 3;
      if (i == 21) s.current_buffer = 1;  // the one mismatch
      pne_flip_identity_add(&id, &s);
    }
    assert(id.total == 30 && id.matches == 29 && id.failures == 0);
    assert(id.max_pending == 3 && id.disp_num == 0);
    assert(pne_flip_identity_index_proven(&id));
    assert(std::strcmp(pne_flip_identity_bubble_blocker(&id),
                       "registration_missing") == 0);
    // Same sequence with registration captured: blocker moves
    // to scanout timing, never to ready.
    id.disp_num = 3;
    assert(std::strcmp(pne_flip_identity_bubble_blocker(&id),
                       "scanout_timing_unproven") == 0);
  }
  // Too few or constant index: identity unproven.
  {
    PneFlipIdentity id{};
    for (std::uint32_t i = 0; i < 29; ++i) {
      s = sample();
      s.submitted_index = i % 3;
      s.current_buffer = static_cast<std::int32_t>(i % 3);
      s.num_flip_pending = 3;
      pne_flip_identity_add(&id, &s);
    }
    assert(!pne_flip_identity_index_proven(&id));
    PneFlipIdentity constant{};
    for (std::uint32_t i = 0; i < 30; ++i) {
      s = sample();
      s.submitted_index = 0;
      s.current_buffer = 0;
      s.num_flip_pending = 3;
      pne_flip_identity_add(&constant, &s);
    }
    assert(!pne_flip_identity_index_proven(&constant));
    // One-buffer scanout lag (pending=1) satisfies the
    // exact queue-depth identity current==submitted-pending
    // and proves the index numbering.
    PneFlipIdentity lagging{};
    for (std::uint32_t i = 0; i < 30; ++i) {
      s = sample();
      s.submitted_index = i % 3;
      s.current_buffer = static_cast<std::int32_t>((i + 2) % 3);
      pne_flip_identity_add(&lagging, &s);
    }
    assert(pne_flip_identity_index_proven(&lagging));
    // Device shape: 27 exact (pending=3) + 3 lagging
    // (pending=1) in the window: every sample satisfies
    // the queue-depth identity for its own pending.
    PneFlipIdentity mixed{};
    for (std::uint32_t i = 0; i < 30; ++i) {
      s = sample();
      s.submitted_index = i % 3;
      s.current_buffer = static_cast<std::int32_t>(
          i < 27 ? i % 3 : (i + 2) % 3);
      s.num_flip_pending = i < 27 ? 3 : 1;
      pne_flip_identity_add(&mixed, &s);
    }
    assert(pne_flip_identity_window_matches(&mixed) == 30);
    assert(pne_flip_identity_index_proven(&mixed));
    // Not relaxed: out-of-range current never matches, and
    // a lag inconsistent with the reported pending never
    // matches either (2 buffers, pending=2 predicts exact,
    // current lagging is a shifted numbering).
    PneFlipIdentity out_of_range{};
    for (std::uint32_t i = 0; i < 30; ++i) {
      s = sample();
      s.submitted_index = i % 3;
      s.current_buffer = 7;
      pne_flip_identity_add(&out_of_range, &s);
    }
    assert(!pne_flip_identity_index_proven(&out_of_range));
    PneFlipIdentity two_buffer_lag{};
    for (std::uint32_t i = 0; i < 30; ++i) {
      s = sample();
      s.disp_num = 2;
      s.submitted_index = i % 2;
      s.current_buffer = static_cast<std::int32_t>((i + 1) % 2);
      s.num_flip_pending = 2;
      pne_flip_identity_add(&two_buffer_lag, &s);
    }
    assert(!pne_flip_identity_index_proven(&two_buffer_lag));
    assert(!pne_flip_identity_index_proven(nullptr));
    pne_flip_identity_add(nullptr, &s);
    pne_flip_identity_add(&id, nullptr);
  }

  // Device shape 2026-12-10 (1f741ae): 19/30 transition,
  // then 60/60 steady; cumulative 79/90, window proven.
  {
    PneFlipIdentity id{};
    for (std::uint32_t i = 0; i < 90; ++i) {
      s = sample();
      s.disp_num = 3;
      s.submitted_index = i % 3;
      s.current_buffer = static_cast<std::int32_t>(i % 3);
      s.num_flip_pending = 3;
      if (i < 11) s.current_buffer = static_cast<std::int32_t>((i + 1) % 3);
      pne_flip_identity_add(&id, &s);
      if (i == 29) assert(!pne_flip_identity_index_proven(&id));
    }
    assert(id.total == 90 && id.matches == 79);
    assert(pne_flip_identity_window_matches(&id) == 30);
    assert(pne_flip_identity_index_proven(&id));
    assert(std::strcmp(pne_flip_identity_bubble_blocker(&id),
                       "scanout_timing_unproven") == 0);
  }

  // Device sequence 2026-12-14 (0.23, klog35): submitted
  // rotating 0/1/2, pending runs [3, 2x12, 3x37, 1, 2x12,
  // 3x43], current==(submitted-pending) mod 3 in 106/106
  // samples. The old lag-0-or-1 matcher scored this
  // 66/90 with window 27/30 (every pending=2 sample a
  // non-match), so index_proven stayed 0 and the overlay
  // never drew. The exact identity proves at sample 30
  // and holds the full window at 90.
  {
    const int pending_runs[][2] = {
        {3, 1}, {2, 12}, {3, 37}, {1, 1}, {2, 12}, {3, 43}};
    PneFlipIdentity id{};
    std::uint32_t i = 0;
    for (const auto& run : pending_runs) {
      for (int k = 0; k < run[1] && i < 90; ++k, ++i) {
        s = sample();
        s.disp_num = 3;
        s.submitted_index = i % 3;
        s.num_flip_pending = run[0];
        s.current_buffer = static_cast<std::int32_t>(
            (i % 3 + 3 - run[0] % 3) % 3);
        pne_flip_identity_add(&id, &s);
        if (i == 29) assert(pne_flip_identity_index_proven(&id));
      }
    }
    assert(id.total == 90 && id.matches == 90 &&
           id.failures == 0);
    assert(pne_flip_identity_window_matches(&id) == 30);
    assert(pne_flip_identity_index_proven(&id));
    // Same sequence with a shifted status numbering
    // (current+1): no sample satisfies the identity.
    PneFlipIdentity shifted{};
    i = 0;
    for (const auto& run : pending_runs) {
      for (int k = 0; k < run[1] && i < 90; ++k, ++i) {
        s = sample();
        s.disp_num = 3;
        s.submitted_index = i % 3;
        s.num_flip_pending = run[0];
        s.current_buffer = static_cast<std::int32_t>(
            (i % 3 + 4 - run[0] % 3) % 3);
        pne_flip_identity_add(&shifted, &s);
      }
    }
    assert(shifted.matches == 0);
    assert(!pne_flip_identity_index_proven(&shifted));
    // Pending outside [0, disp_num] never matches.
    s = sample();
    s.disp_num = 3;
    s.submitted_index = 0;
    s.current_buffer = 0;
    s.num_flip_pending = 4;
    assert(!pne_flip_identity_sample_matches(&s));
    s.num_flip_pending = -1;
    assert(!pne_flip_identity_sample_matches(&s));
  }

  // Registration capture: evidenced shape (3 buffers,
  // 3840x2160, pitch 3840) is retained; every incoherence
  // fails closed and is not stored.
  assert(pne_display_registration_valid(0, 7, 0, 3, 0, 1,
                                        3840, 2160, 3840));
  assert(!pne_display_registration_valid(-1, 7, 0, 3, 0, 1,
                                         3840, 2160, 3840));
  assert(!pne_display_registration_valid(0, 0, 0, 3, 0, 1,
                                         3840, 2160, 3840));
  assert(!pne_display_registration_valid(0, 7, -1, 3, 0, 1,
                                         3840, 2160, 3840));
  assert(!pne_display_registration_valid(0, 7, 0, 0, 0, 1,
                                         3840, 2160, 3840));
  assert(!pne_display_registration_valid(0, 7, 0, 17, 0, 1,
                                         3840, 2160, 3840));
  assert(!pne_display_registration_valid(0, 7, 0, 3, 1, 1,
                                         3840, 2160, 3840));
  assert(!pne_display_registration_valid(0, 7, 0, 3, 0, 0,
                                         3840, 2160, 3840));
  assert(!pne_display_registration_valid(0, 7, 0, 3, 0, 1,
                                         0, 2160, 3840));
  assert(!pne_display_registration_valid(0, 7, 0, 3, 0, 1,
                                         3840, 0, 3840));
  assert(!pne_display_registration_valid(0, 7, 0, 3, 0, 1,
                                         3840, 2160, 3839));
  // Registration log: stored moves blocker only to scanout
  // timing, never ready; not stored names the missing
  // registration. No addresses in the line.
  {
    PneDisplayRegistrationLog reg{};
    reg.result = 0; reg.stored = 1; reg.handle = 7;
    reg.start = 0; reg.num = 3; reg.nulls = 0;
    reg.pixel_format = -2013265920; reg.tiling_mode = 0;
    reg.aspect_ratio = 0; reg.width = 3840; reg.height = 2160;
    reg.pitch = 3840; reg.option = 8; reg.generation = 4;
    reg.adapter_qualified = 1; reg.adapter_blocker = "none";
    char rline[320];
    assert(pne_display_registration_format(rline, sizeof(rline),
                                           &reg) > 0);
    assert(std::strstr(rline, "display_registration result=0 "
        "stored=1 handle=7 start=0 num=3 nulls=0") == rline);
    assert(std::strstr(rline, "3840x2160 pitch=3840 option=8 "
        "gen=4 adapter_qualified=1 adapter_blocker=none "
        "bubble_blocker=scanout_timing_unproven\n")
        != nullptr);
    reg.stored = 0;
    assert(pne_display_registration_format(rline, sizeof(rline),
                                           &reg) > 0);
    assert(std::strstr(rline, "stored=0") != nullptr);
    assert(std::strstr(rline, "bubble_blocker="
        "registration_missing\n") != nullptr);
    assert(pne_display_registration_format(nullptr, 0, &reg) == -1);
    assert(pne_display_registration_format(rline, sizeof(rline),
                                           nullptr) == -1);
  }

  // Adapter qualification: evidenced 3840x2160 A2R10 tile
  // qualifies; unknown format/tiling, unaligned tiled pitch,
  // unretained index range and invalid registration fail
  // closed with named blockers. A8R8 linear also qualifies.
  {
    const int32_t a2r10 = (int32_t)0x88000000u;
    const int32_t a8r8 = (int32_t)0x80000000u;
    assert(pne_adapter_qualified(0,7,0,3,0,1,a2r10,0,3840,2160,3840));
    assert(pne_adapter_qualified(0,7,0,3,0,1,a8r8,1,1920,1080,1920));
    assert(!pne_adapter_qualified(0,7,0,3,0,1,1234,0,3840,2160,3840));
    assert(std::strcmp(pne_adapter_blocker(0,7,0,3,0,1,1234,0,
        3840,2160,3840), "adapter_format_unqualified") == 0);
    assert(!pne_adapter_qualified(0,7,0,3,0,1,a2r10,2,3840,2160,3840));
    assert(!pne_adapter_qualified(0,7,0,3,0,1,a2r10,0,3840,2160,3900));
    assert(!pne_adapter_qualified(0,7,14,3,0,1,a2r10,0,3840,2160,3840));
    assert(!pne_adapter_qualified(-1,7,0,3,0,1,a2r10,0,3840,2160,3840));
    assert(!pne_adapter_qualified(0,7,0,3,1,1,a2r10,0,3840,2160,3840));
  }
  std::printf("flip_status_probe ok\n");
  return 0;
}
