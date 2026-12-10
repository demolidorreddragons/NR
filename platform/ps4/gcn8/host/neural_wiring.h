#pragma once
#include "frame_capture_evidence.h"
#include "neural_dispatch_plan.h"
namespace pne::gcn8 {
// Join pixels/export evidence to neural dispatch planning.
// Planning only: never submits, presents, or writes display.
// Gate fields are copied individually so blockers stay causal;
// ready still requires every dispatch blocker (incl. semantics)
// to clear in build_neural_dispatch_plan.
NeuralDispatchError build_neural_dispatch_plan_gated(
    NeuralDispatchRequest request, const PixelsExportGate& gate,
    NeuralTileDispatch* tiles, std::size_t tile_capacity,
    NeuralDispatchPlan* plan) noexcept;
}  // namespace pne::gcn8
