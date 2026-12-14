// Host tests for the one-frame-delayed FG pipeline
// (fg_pipeline.h): gen(N-2,N-1) presented at submit N with
// the real N queued behind it, sequence/freshness fail-closed.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "fg_pipeline.h"

namespace {
bool eq(const char* a, const char* b) {
  return std::strcmp(a, b) == 0;
}
constexpr std::uint64_t kInterval = 33332;
}  // namespace

int main() {
  // Happy path: presents 10, 11 -> synthesize gen(10,11) ->
  // submit 12 presents it and queues real 12 behind.
  {
    PneFgPipeline p;
    pne_fg_pipeline_init(&p);
    assert(!pne_fg_pipeline_on_present(&p, 7, 10, 1, 1000000));
    assert(pne_fg_pipeline_on_present(
        &p, 7, 11, 2, 1000000 + kInterval));
    assert(eq(pne_fg_pipeline_mark_synthesized(
                  &p, 10, 11, 1000000 + kInterval + 2000),
              "none"));
    assert(eq(pne_fg_pipeline_decide_submit(
                  &p, 12, 1000000 + kInterval + 3000, kInterval),
              "none"));
    // Consumed: the same generated frame never substitutes
    // a second submit.
    assert(eq(pne_fg_pipeline_decide_submit(
                  &p, 13, 1000000 + kInterval + 4000, kInterval),
              "fg_pipeline_content_missing"));
  }
  // Wrong submit slot: gen(10,11) at submit 11 (too early,
  // frame 11 itself) or 13 (stale) both block.
  for (const std::uint64_t submit : {11ull, 13ull}) {
    PneFgPipeline p;
    pne_fg_pipeline_init(&p);
    pne_fg_pipeline_on_present(&p, 7, 10, 1, 1000000);
    pne_fg_pipeline_on_present(&p, 7, 11, 2,
                               1000000 + kInterval);
    assert(eq(pne_fg_pipeline_mark_synthesized(
                  &p, 10, 11, 1000000 + kInterval),
              "none"));
    assert(eq(pne_fg_pipeline_decide_submit(
                  &p, submit, 1000000 + kInterval, kInterval),
              "fg_pipeline_submit_sequence_mismatch"));
    assert(p.content_ready);  // not consumed by a bad decide
  }
  // New present invalidates earlier synthesized content:
  // gen(10,11) must not present at submit 13 after 12 lands.
  {
    PneFgPipeline p;
    pne_fg_pipeline_init(&p);
    pne_fg_pipeline_on_present(&p, 7, 10, 1, 1000000);
    pne_fg_pipeline_on_present(&p, 7, 11, 2,
                               1000000 + kInterval);
    assert(eq(pne_fg_pipeline_mark_synthesized(
                  &p, 10, 11, 1000000 + kInterval),
              "none"));
    assert(pne_fg_pipeline_on_present(
        &p, 7, 12, 0, 1000000 + 2 * kInterval));
    assert(!p.content_ready);
    assert(eq(pne_fg_pipeline_decide_submit(
                  &p, 13, 1000000 + 2 * kInterval, kInterval),
              "fg_pipeline_content_missing"));
    // Pair is now (11,12); marking the old pair blocks.
    assert(eq(pne_fg_pipeline_mark_synthesized(
                  &p, 10, 11, 1000000 + 2 * kInterval),
              "fg_pipeline_pair_mismatch"));
  }
  // Sequence gap / generation change resets the pair.
  {
    PneFgPipeline p;
    pne_fg_pipeline_init(&p);
    pne_fg_pipeline_on_present(&p, 7, 10, 1, 1000000);
    assert(!pne_fg_pipeline_on_present(
        &p, 7, 12, 0, 1000000 + 2 * kInterval));
    assert(p.previous_sequence == 0 && p.current_sequence == 12);
    assert(!pne_fg_pipeline_on_present(
        &p, 8, 13, 1, 1000000 + 3 * kInterval));
    assert(p.generation == 8 && p.previous_sequence == 0);
  }
  // Stale content: synthesized more than an interval ago, or
  // decided more than two intervals after current presented.
  {
    PneFgPipeline p;
    pne_fg_pipeline_init(&p);
    pne_fg_pipeline_on_present(&p, 7, 10, 1, 1000000);
    pne_fg_pipeline_on_present(&p, 7, 11, 2,
                               1000000 + kInterval);
    assert(eq(pne_fg_pipeline_mark_synthesized(
                  &p, 10, 11, 1000000 + kInterval),
              "none"));
    assert(eq(pne_fg_pipeline_decide_submit(
                  &p, 12, 1000000 + 2 * kInterval + 1, kInterval),
              "fg_pipeline_content_stale"));
  }
  // Synthesis marked before the previous frame presented is
  // not credible content.
  {
    PneFgPipeline p;
    pne_fg_pipeline_init(&p);
    pne_fg_pipeline_on_present(&p, 7, 10, 1, 1000000);
    pne_fg_pipeline_on_present(&p, 7, 11, 2,
                               1000000 + kInterval);
    assert(eq(pne_fg_pipeline_mark_synthesized(&p, 10, 11, 999999),
              "fg_pipeline_synthesis_stale"));
    assert(!p.content_ready);
  }
  // Same buffer twice is one frame, not a pair.
  {
    PneFgPipeline p;
    pne_fg_pipeline_init(&p);
    pne_fg_pipeline_on_present(&p, 7, 10, 1, 1000000);
    assert(!pne_fg_pipeline_on_present(
        &p, 7, 11, 1, 1000000 + kInterval));
    assert(p.previous_sequence == 0 && p.current_sequence == 11);
    assert(eq(pne_fg_pipeline_mark_synthesized(
                  &p, 10, 11, 1000000 + kInterval),
              "fg_pipeline_pair_mismatch"));
  }
  std::printf("fg_pipeline ok\n");
  return 0;
}
