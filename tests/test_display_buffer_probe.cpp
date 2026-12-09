#include "display_buffer_probe.h"
#include <cassert>
#include <cstdio>
using namespace pne::gcn8;
int main() {
  DisplayBufferState st{};
  DisplayBufferSample s{}; s.handle=1; s.buffer_num=3;
  s.attribute_present=true; s.pixel_format=0x80000000;
  s.tiling_mode=0; s.width=1920; s.height=1080; s.pitch_in_pixel=1920;
  assert(display_buffer_observe(&st,s));
  assert(st.registrations==1 && st.invalid==0);
  auto bad=s; bad.null_address_count=1;
  assert(display_buffer_observe(&st,bad)); assert(st.invalid==1);
  bad=s; bad.pitch_in_pixel=100;
  assert(display_buffer_observe(&st,bad)); assert(st.invalid==2);
  auto lin=s; lin.tiling_mode=1; lin.result=-1;
  assert(display_buffer_observe(&st,lin));
  assert(st.registrations==2 && st.failed==1 && st.attribute_changes==1);
  assert(!display_buffer_observe(nullptr,s));
  std::printf("display_buffer_probe ok\n");
}
