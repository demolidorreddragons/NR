#include "neural_fg_dispatch.h"
#include <cassert>
#include <cstdio>
#include <cstring>
static PneNeuralFgDispatchInput good() {
  PneNeuralFgDispatchInput in{};
  in.gate = {1,1,1,1,1,1,1};
  in.shader_semantics_complete = 1;
  in.descriptor_qualified = 1;
  in.own_flip_proven = 1;
  in.generation = 2; in.sequence = 10;
  in.now_us = 100; in.deadline_us = 200;
  in.width = 3840; in.height = 2160;
  in.tile_size = 64; in.stage_count = 14;
  return in;
}
int main() {
  PneNeuralFgDispatchState st{};
  auto in = good();
  auto v = pne_neural_fg_dispatch_evaluate(&st, &in);
  assert(v.authorized && v.tiles == 2040 && v.dispatches == 28560);
  v = pne_neural_fg_dispatch_evaluate(&st, &in);
  assert(!v.authorized && std::strcmp(v.blocker, "dispatch_replay") == 0);
  in.sequence = 11; in.gate.export_verified = 0;
  v = pne_neural_fg_dispatch_evaluate(&st, &in);
  assert(!v.authorized && std::strcmp(v.blocker, "export_unverified") == 0);
  in = good(); in.sequence = 11; in.shader_semantics_complete = 0;
  v = pne_neural_fg_dispatch_evaluate(&st, &in);
  assert(!v.authorized && std::strcmp(v.blocker, "shader_semantics_incomplete") == 0);
  in = good(); in.sequence = 11; in.own_flip_proven = 0;
  v = pne_neural_fg_dispatch_evaluate(&st, &in);
  assert(!v.authorized && std::strcmp(v.blocker, "own_flip_unproven") == 0);
  in = good(); in.sequence = 11; in.now_us = 200;
  v = pne_neural_fg_dispatch_evaluate(&st, &in);
  assert(!v.authorized && std::strcmp(v.blocker, "dispatch_deadline_missed") == 0);
  in = good(); in.sequence = 11;
  v = pne_neural_fg_dispatch_evaluate(&st, &in);
  assert(v.authorized);
  std::printf("neural_fg_dispatch ok\n");
}
