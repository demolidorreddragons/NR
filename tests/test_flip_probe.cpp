#include "flip_probe.h"
#include <cassert>
#include <cstdio>
using namespace pne::gcn8;
static FlipProbeSample s(std::uint64_t t, std::uint32_t idx) {
  FlipProbeSample in{}; in.timestamp_us=t; in.submit_count=2;
  in.dcb_total_bytes=4096; in.dcb_max_bytes=3000;
  in.ccb_total_bytes=512; in.ccb_max_bytes=512;
  in.video_out_handle=7; in.display_buffer_index=idx;
  in.flip_mode=1; in.flip_arg=static_cast<std::int64_t>(t);
  return in;
}
int main() {
  FlipProbeState st{};
  assert(!flip_probe_observe(nullptr, s(1,0), 600));
  assert(flip_probe_observe(&st, s(1000,0), 3));       // first logs
  assert(!flip_probe_observe(&st, s(2000,1), 3));
  assert(flip_probe_observe(&st, s(3000,0), 3));       // periodic
  assert(st.flips==3 && st.display_index_mask==0b11);
  assert(st.video_out_handle_changes==0 && st.flip_mode_changes==0);
  assert(st.flip_arg_changes==2 && st.repeated_display_index==0);
  auto bad=s(3000,1); assert(!flip_probe_observe(&st,bad,3));  // non-monotonic
  bad=s(4000,1); bad.submit_count=0;
  assert(!flip_probe_observe(&st,bad,3));
  assert(st.invalid_samples==2 && st.flips==3);
  auto odd=s(4000,1); odd.video_out_handle=9; odd.flip_mode=2;
  odd.null_gpu_addr_count=1; odd.zero_size_count=1; odd.arrays_truncated=true;
  assert(!flip_probe_observe(&st,odd,0));
  assert(st.video_out_handle_changes==1 && st.flip_mode_changes==1);
  assert(st.null_gpu_addr_flips==1 && st.zero_size_flips==1);
  assert(st.truncated_flips==1 && st.repeated_display_index==0);
  std::printf("flip_probe ok\n");
  return 0;
}
