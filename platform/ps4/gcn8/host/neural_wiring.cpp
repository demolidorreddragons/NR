#include "neural_wiring.h"
namespace pne::gcn8 {
NeuralDispatchError build_neural_dispatch_plan_gated(
    NeuralDispatchRequest request, const PixelsExportGate& gate,
    NeuralTileDispatch* tiles, std::size_t tile_capacity,
    NeuralDispatchPlan* plan) noexcept {
  request.evidence.pixels_coherent = gate.pixels_coherent;
  request.evidence.audited_export_verified = gate.audited_export_verified;
  return build_neural_dispatch_plan(request, tiles, tile_capacity, plan);
}
}  // namespace pne::gcn8
