#include "neural_wiring.h"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace pne::gcn8;
int main(){
 SrTileDecision d{}; d.scale=SrScale::x4;
 std::size_t n=0; auto* blocks=neural_template_blocks(&n);
 NeuralDispatchRequest req{}; req.frame_width=64; req.frame_height=64;
 req.decisions=&d; req.decision_count=1; req.blocks=blocks; req.block_count=n;
 req.channels=32; req.cmdbuf_capacity_dwords=1u<<20;
 // Caller-asserted evidence must not survive a closed gate.
 req.evidence.pixels_coherent=true; req.evidence.audited_export_verified=true;
 NeuralTileDispatch tile{}; NeuralDispatchPlan plan{};
 PixelsExportGate closed{};
 assert(build_neural_dispatch_plan_gated(req,closed,&tile,1,&plan)==NeuralDispatchError::none);
 assert(!plan.ready);
 assert(plan.blockers & (1u<<11)); assert(plan.blockers & (1u<<12));
 assert(std::strcmp(neural_dispatch_blocker_string(1u<<11),"pixels_unproven")==0);
 assert(std::strcmp(neural_dispatch_blocker_string(1u<<12),"export_unverified")==0);
 PixelsExportGate pixels_only{}; pixels_only.pixels_coherent=true;
 assert(build_neural_dispatch_plan_gated(req,pixels_only,&tile,1,&plan)==NeuralDispatchError::none);
 assert(!(plan.blockers & (1u<<11))); assert(plan.blockers & (1u<<12)); assert(!plan.ready);
 PixelsExportGate open{}; open.pixels_coherent=true; open.audited_export_verified=true; open.ready_for_neural_fg_wiring=true;
 assert(build_neural_dispatch_plan_gated(req,open,&tile,1,&plan)==NeuralDispatchError::none);
 assert(!(plan.blockers & ((1u<<11)|(1u<<12))));
 assert(!plan.ready); // semantics/descriptor/probe etc. still block
 std::printf("neural_wiring ok\n");
}
