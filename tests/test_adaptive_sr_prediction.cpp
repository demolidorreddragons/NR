// Host tests for the adaptive SR prediction contract:
// predict next frame -> precompute predicted tiles -> correct on miss.
#include <cassert>
#include <cmath>
#include <cstdio>

#include "adaptive_sr_prediction.h"

using namespace pne::gcn8;

static SrTileInput tile(float vis, float motion, float detail,
                        bool cache = false) {
    SrTileInput t;
    t.visibility = vis;
    t.motion = motion;
    t.detail = detail;
    t.cache_valid = cache;
    return t;
}

static bool near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

int main() {
    // Camera-motion estimation from flip history.
    {
        SrFlipSample samples[3] = {{0, 0.0f, 0.0f},
                                   {16667, 1.0f, 0.0f},
                                   {33334, 2.0f, 0.5f}};
        SrCameraMotion m = estimate_camera_motion(samples, 3, false);
        assert(near(m.velocity_x_tiles, 1.0f));
        assert(near(m.velocity_y_tiles, 0.5f));
        assert(m.confidence > 0.5f);
        // Scene cut: no prediction, fail closed.
        m = estimate_camera_motion(samples, 3, true);
        assert(m.confidence == 0.0f);
        assert(m.scene_cut);
        // Broken timing: no prediction.
        samples[2].timestamp_us = samples[1].timestamp_us;
        m = estimate_camera_motion(samples, 3, false);
        assert(m.confidence == 0.0f);
    }

    // Pan right: new content enters at the right edge, predicted
    // visible with no cache; existing content shifts left.
    {
        SrTileInput current[8];
        for (auto& t : current) t = tile(1, 0, 0.8f, true);
        SrTileInput predicted[8];
        SrCameraMotion motion;
        motion.velocity_x_tiles = 1.0f;  // camera right 1 tile/frame
        motion.confidence = 1.0f;
        SrPredictionStats stats;
        assert(predict_next_frame_tiles(current, 4, 2, motion, predicted,
                                        &stats) == SrPredictionError::none);
        assert(stats.entering_tiles == 2);  // right column, both rows
        assert(predicted[3].visibility > 0.9f);
        assert(!predicted[3].cache_valid);  // entering: precompute it
        assert(predicted[0].visibility > 0.9f);
        // Fast motion: cache is not carried over.
        assert(!predicted[0].cache_valid);
    }

    // Still camera, confident: prediction is identity, cache kept.
    {
        SrTileInput current[4];
        for (auto& t : current) t = tile(1, 0, 0.5f, true);
        SrTileInput predicted[4];
        SrCameraMotion motion;
        motion.confidence = 1.0f;
        SrPredictionStats stats;
        assert(predict_next_frame_tiles(current, 2, 2, motion, predicted,
                                        &stats) == SrPredictionError::none);
        assert(stats.entering_tiles == 0);
        for (const auto& t : predicted) {
            assert(t.cache_valid);
            assert(near(t.detail, 0.5f));
        }
    }

    // Scene cut: zero-confidence prediction schedules nothing.
    {
        SrTileInput current[4];
        for (auto& t : current) t = tile(1, 0, 1.0f, true);
        SrTileInput predicted[4];
        SrCameraMotion motion;
        motion.velocity_x_tiles = 2.0f;
        motion.confidence = 1.0f;
        motion.scene_cut = true;
        assert(predict_next_frame_tiles(current, 2, 2, motion, predicted,
                                        nullptr) == SrPredictionError::none);
        for (const auto& t : predicted) {
            assert(sr_tile_importance(t) == 0.0f);
            assert(!t.cache_valid);
        }
    }

    // Correction: a tile the prediction undervalued is rescheduled
    // from actual scores without cache credit; correct tiles keep
    // their precomputed prediction.
    {
        SrTileInput predicted[2] = {tile(1, 0, 0.9f, true),
                                    tile(0, 0, 0.0f, false)};
        SrTileInput actual[2] = {tile(1, 0, 0.9f, true),
                                 tile(1, 0, 1.0f, true)};
        SrTileInput corrected[2];
        SrReconcileStats stats;
        assert(reconcile_prediction(predicted, actual, 2, 0.25f, corrected,
                                    &stats) == SrPredictionError::none);
        assert(stats.corrected_tiles == 1);
        assert(corrected[0].cache_valid);    // prediction held
        assert(!corrected[1].cache_valid);   // corrected: recompute
        assert(near(corrected[1].detail, 1.0f));
        assert(stats.mean_importance_error > 0.0f);
    }

    // Error paths fail closed.
    {
        SrTileInput tiles[1] = {tile(1, 0, 1)};
        SrTileInput out[1];
        SrCameraMotion motion;
        assert(predict_next_frame_tiles(nullptr, 1, 1, motion, out,
                                        nullptr) ==
               SrPredictionError::null_tiles);
        assert(predict_next_frame_tiles(tiles, 0, 1, motion, out,
                                        nullptr) ==
               SrPredictionError::bad_grid);
        assert(reconcile_prediction(nullptr, tiles, 1, 0.25f, out,
                                    nullptr) ==
               SrPredictionError::null_tiles);
    }

    std::printf("adaptive_sr_prediction: all tests passed\n");
    return 0;
}
