// FG submit-history pair identity: last two submitted real
// frames, never currentBuffer ring arithmetic.
#include <cassert>
#include <cstring>

#include "fg_submit_history.h"

namespace {
bool eq(const char* a, const char* b) {
  return std::strcmp(a, b) == 0;
}
void add(PneFgSubmitHistory* h, uint64_t seq, int32_t index,
         uint64_t us) {
  pne_fg_submit_history_add(h, 0, seq, 7, 3, index, 1, us);
}
}  // namespace

int main() {
  PneFgSubmitHistory h;
  pne_fg_submit_history_init(&h);
  PneFgSubmitPair pair{};
  assert(eq(pne_fg_submit_history_pair(&h, 7, 3, 0, 3, 33332,
                                       1000000, &pair),
            "fg_submit_history_missing"));
  // Non-ring index order is identity as submitted, not +1 mod.
  add(&h, 10, 2, 966668);
  add(&h, 11, 0, 1000000);
  assert(eq(pne_fg_submit_history_pair(&h, 7, 3, 0, 3, 33332,
                                       1010000, &pair),
            "none"));
  assert(pair.previous.sequence == 10 &&
         pair.previous.index == 2);
  assert(pair.current.sequence == 11 && pair.current.index == 0);
  assert(pair.submit_sequence == 12);
  // Nonzero game start: absolute indices judged in range.
  pne_fg_submit_history_init(&h);
  pne_fg_submit_history_add(&h, 0, 20, 7, 3, 5, 1, 966668);
  pne_fg_submit_history_add(&h, 0, 21, 7, 3, 3, 1, 1000000);
  assert(eq(pne_fg_submit_history_pair(&h, 7, 3, 3, 3, 33332,
                                       1010000, &pair),
            "none"));
  assert(pair.previous.index == 5 && pair.current.index == 3);
  // Generation / handle mismatch blocks by name.
  assert(eq(pne_fg_submit_history_pair(&h, 8, 3, 3, 3, 33332,
                                       1010000, &pair),
            "fg_submit_history_generation_mismatch"));
  assert(eq(pne_fg_submit_history_pair(&h, 7, 4, 3, 3, 33332,
                                       1010000, &pair),
            "fg_submit_history_handle_mismatch"));
  // Stale pair (title stalled) blocks.
  assert(eq(pne_fg_submit_history_pair(&h, 7, 3, 3, 3, 33332,
                                       1200000, &pair),
            "fg_submit_history_stale"));
  // A sequence gap resets: frames either side of a dropped
  // submit are never claimed consecutive.
  add(&h, 23, 4, 1033332);
  assert(eq(pne_fg_submit_history_pair(&h, 7, 3, 3, 3, 33332,
                                       1040000, &pair),
            "fg_submit_history_missing"));
  // A failed submit breaks consecutiveness too.
  pne_fg_submit_history_init(&h);
  add(&h, 30, 0, 966668);
  pne_fg_submit_history_add(&h, -1, 31, 7, 3, 1, 1, 1000000);
  add(&h, 32, 2, 1033332);
  assert(eq(pne_fg_submit_history_pair(&h, 7, 3, 0, 3, 33332,
                                       1040000, &pair),
            "fg_submit_history_missing"));
  // Same index twice is not a pair.
  pne_fg_submit_history_init(&h);
  add(&h, 40, 1, 966668);
  add(&h, 41, 1, 1000000);
  assert(eq(pne_fg_submit_history_pair(&h, 7, 3, 0, 3, 33332,
                                       1010000, &pair),
            "fg_submit_history_index_invalid"));
  // Burst pair (catch-up submits, spacing near zero) is not
  // a cadence pair.
  pne_fg_submit_history_init(&h);
  add(&h, 50, 0, 999000);
  add(&h, 51, 1, 1000000);
  assert(eq(pne_fg_submit_history_pair(&h, 7, 3, 0, 3, 33332,
                                       1010000, &pair),
            "fg_submit_history_stale"));
  return 0;
}
