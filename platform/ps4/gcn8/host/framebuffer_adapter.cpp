#include "framebuffer_adapter.h"

#include <limits>

namespace pne::gcn8 {
namespace {

bool same_geometry(const FbFrameDesc& a, const FbFrameDesc& b) noexcept {
    return a.width == b.width && a.height == b.height &&
           a.tile_width == b.tile_width && a.tile_height == b.tile_height &&
           a.bytes_per_pixel == b.bytes_per_pixel &&
           a.stride_bytes == b.stride_bytes;
}

bool finite_score(float v) noexcept { return v == v && v - v == 0.0f; }

// Frame-time bucket ceilings (us); the last bucket is "above the
// final ceiling". Shared by fb_metrics_record/summarize so the
// two can never disagree on bucket boundaries.
constexpr std::uint32_t kFrameTimeBucketCeilingsUs[] = {8000, 11000,
                                                        16667, 22000,
                                                        33400};
constexpr std::size_t kFrameTimeBucketCount =
    sizeof(kFrameTimeBucketCeilingsUs) /
        sizeof(kFrameTimeBucketCeilingsUs[0]) +
    1;

}  // namespace

bool fb_tile_grid(const FbFrameDesc& desc, std::uint32_t* grid_w,
                  std::uint32_t* grid_h) noexcept {
    if (grid_w != nullptr) *grid_w = 0;
    if (grid_h != nullptr) *grid_h = 0;
    if (desc.width == 0 || desc.height == 0 || desc.tile_width == 0 ||
        desc.tile_height == 0 || desc.bytes_per_pixel == 0) {
        return false;
    }
    if (desc.checkerboard_phase != kFbPhaseUnknown &&
        desc.checkerboard_phase > 1) {
        return false;
    }
    const std::uint64_t min_stride =
        static_cast<std::uint64_t>(desc.width) * desc.bytes_per_pixel;
    if (desc.stride_bytes < min_stride) return false;
    // Total staging size must not overflow.
    if (desc.height > 1 &&
        desc.stride_bytes >
            (std::numeric_limits<std::uint64_t>::max() - min_stride) /
                (desc.height - 1)) {
        return false;
    }
    const std::uint64_t gw =
        (static_cast<std::uint64_t>(desc.width) + desc.tile_width - 1) /
        desc.tile_width;
    const std::uint64_t gh =
        (static_cast<std::uint64_t>(desc.height) + desc.tile_height - 1) /
        desc.tile_height;
    if (gw > kMaxSrTiles || gh > kMaxSrTiles || gw * gh > kMaxSrTiles) {
        return false;
    }
    if (grid_w != nullptr) *grid_w = static_cast<std::uint32_t>(gw);
    if (grid_h != nullptr) *grid_h = static_cast<std::uint32_t>(gh);
    return true;
}

std::size_t fb_temporal_cache_flush(FbTemporalCacheEntry* cache,
                                    std::size_t count) noexcept {
    if (cache == nullptr) return 0;
    std::size_t dropped = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (cache[i].valid) ++dropped;
        cache[i] = FbTemporalCacheEntry{};
    }
    return dropped;
}

FbFrameVerdict plan_framebuffer_frame(const FbFrameInput& input,
                                      const FbAdapterConfig& config,
                                      FbTemporalCacheEntry* cache,
                                      FbFrameDesc* cache_desc,
                                      FbTilePlan* output,
                                      std::size_t output_capacity) noexcept {
    FbFrameVerdict verdict;
    auto plain = [&](FbAdapterError error) {
        verdict.kind = FbFrameKind::plain_flip;
        verdict.error = error;
        if (output != nullptr) {
            const std::size_t n =
                input.tile_count < output_capacity ? input.tile_count
                                                   : output_capacity;
            for (std::size_t i = 0; i < n; ++i) output[i] = FbTilePlan{};
            verdict.stats.plain_tiles = static_cast<std::uint32_t>(n);
        }
        return verdict;
    };

    if (cache == nullptr || cache_desc == nullptr) {
        return plain(FbAdapterError::null_input);
    }
    if (output == nullptr) return plain(FbAdapterError::null_output);
    if (input.tiles == nullptr || input.content_hashes == nullptr) {
        return plain(FbAdapterError::null_input);
    }

    std::uint32_t grid_w = 0;
    std::uint32_t grid_h = 0;
    if (!fb_tile_grid(input.desc, &grid_w, &grid_h)) {
        // Distinguish oversize grids from malformed geometry only
        // when the geometry is otherwise plausible.
        const bool plausible = input.desc.width != 0 &&
                               input.desc.height != 0 &&
                               input.desc.tile_width != 0 &&
                               input.desc.tile_height != 0;
        return plain(plausible ? FbAdapterError::too_many_tiles
                               : FbAdapterError::bad_geometry);
    }
    verdict.stats.grid_w = grid_w;
    verdict.stats.grid_h = grid_h;
    const std::size_t tile_count =
        static_cast<std::size_t>(grid_w) * grid_h;
    if (input.tile_count != tile_count || output_capacity < tile_count) {
        return plain(FbAdapterError::bad_scores);
    }
    for (std::size_t i = 0; i < tile_count; ++i) {
        if (!finite_score(input.tiles[i].visibility) ||
            !finite_score(input.tiles[i].motion) ||
            !finite_score(input.tiles[i].detail)) {
            return plain(FbAdapterError::bad_scores);
        }
    }
    if (config.cost_per_budget_unit_us == 0 || input.flip_deadline_us == 0 ||
        input.now_us == 0 || input.now_us >= input.flip_deadline_us) {
        return plain(FbAdapterError::bad_deadline);
    }

    // Temporal invalidation before any reuse is credited.
    if (!same_geometry(*cache_desc, input.desc)) {
        verdict.stats.cache_invalidated += static_cast<std::uint32_t>(
            fb_temporal_cache_flush(cache, tile_count));
        *cache_desc = input.desc;
    }
    if (input.scene_cut) {
        verdict.stats.cache_invalidated += static_cast<std::uint32_t>(
            fb_temporal_cache_flush(cache, tile_count));
        if (!input.scores_are_actual) {
            return plain(FbAdapterError::none);
        }
    }
    if (!finite_score(input.prediction_confidence) ||
        input.prediction_confidence <= 0.0f ||
        input.prediction_confidence > 1.0f) {
        if (!input.scores_are_actual) return plain(FbAdapterError::none);
    }

    // Deadline shrinks the scheduler budget; it never grows it.
    const std::uint64_t remaining_us =
        input.flip_deadline_us - input.now_us;
    if (remaining_us <= config.deadline_reserve_us) {
        return plain(FbAdapterError::bad_deadline);
    }
    const std::uint64_t usable_us =
        remaining_us - config.deadline_reserve_us;
    const std::uint64_t deadline_budget =
        usable_us / config.cost_per_budget_unit_us;
    std::uint32_t allowed = config.schedule.budget;
    if (deadline_budget < allowed) {
        allowed = static_cast<std::uint32_t>(deadline_budget);
    }
    verdict.stats.budget_allowed = allowed;

    // Derive cache validity from hash/scale/phase/age, never from
    // the caller's cache_valid flag alone.
    SrTileInput scored[kMaxSrTiles];
    for (std::size_t i = 0; i < tile_count; ++i) {
        scored[i] = input.tiles[i];
        const FbTemporalCacheEntry& e = cache[i];
        const bool age_ok =
            input.desc.frame_index >= e.frame_index &&
            input.desc.frame_index - e.frame_index <=
                config.max_cache_age_frames;
        scored[i].cache_valid =
            e.valid && age_ok && e.scale != SrScale::fallback &&
            e.content_hash == input.content_hashes[i] &&
            input.desc.checkerboard_phase != kFbPhaseUnknown &&
            e.checkerboard_phase == input.desc.checkerboard_phase;
    }

    SrScheduleConfig schedule = config.schedule;
    schedule.budget = allowed;
    SrTileDecision decisions[kMaxSrTiles];
    std::uint32_t spent = 0;
    const SrScheduleError err = schedule_adaptive_sr_tiles(
        scored, tile_count, schedule, decisions, &spent);
    if (err != SrScheduleError::none) return plain(FbAdapterError::bad_scores);

    verdict.stats.budget_spent = spent;
    verdict.stats.estimated_finish_us =
        input.now_us +
        static_cast<std::uint64_t>(spent) * config.cost_per_budget_unit_us;
    verdict.stats.deadline_met =
        verdict.stats.estimated_finish_us + config.deadline_reserve_us <=
        input.flip_deadline_us;
    if (!verdict.stats.deadline_met) {
        return plain(FbAdapterError::bad_deadline);
    }

    for (std::size_t i = 0; i < tile_count; ++i) {
        if (decisions[i].from_cache) {
            output[i].action = FbTileAction::from_cache;
            output[i].scale = cache[i].scale;  // scale actually cached
            ++verdict.stats.cache_tiles;
        } else if (decisions[i].scale != SrScale::fallback) {
            output[i].action = FbTileAction::neural;
            output[i].scale = decisions[i].scale;
            ++verdict.stats.neural_tiles;
            cache[i].content_hash = input.content_hashes[i];
            cache[i].frame_index = input.desc.frame_index;
            cache[i].scale = decisions[i].scale;
            cache[i].checkerboard_phase = input.desc.checkerboard_phase;
            cache[i].valid = true;
        } else {
            output[i] = FbTilePlan{};
            ++verdict.stats.plain_tiles;
        }
    }
    verdict.kind = FbFrameKind::composite;
    verdict.error = FbAdapterError::none;
    return verdict;
}

void fb_metrics_record(FbMetrics* metrics, const FbFrameVerdict& verdict,
                       std::uint32_t frame_time_us,
                       std::uint64_t finish_us, std::uint64_t deadline_us,
                       float prediction_error) noexcept {
    if (metrics == nullptr) return;
    ++metrics->frames;
    if (verdict.kind == FbFrameKind::plain_flip) {
        ++metrics->plain_flips;
        ++metrics->consecutive_plain_flips;
        if (metrics->consecutive_plain_flips >
            metrics->max_consecutive_plain_flips) {
            metrics->max_consecutive_plain_flips =
                metrics->consecutive_plain_flips;
        }
    } else {
        ++metrics->composite_frames;
        metrics->consecutive_plain_flips = 0;
    }
    if (verdict.error != FbAdapterError::none) ++metrics->error_frames;
    metrics->neural_tiles += verdict.stats.neural_tiles;
    metrics->cache_tiles += verdict.stats.cache_tiles;
    metrics->plain_tiles += verdict.stats.plain_tiles;
    metrics->cache_invalidations += verdict.stats.cache_invalidated;
    if (finish_us != 0 && deadline_us != 0 && finish_us > deadline_us) {
        ++metrics->deadline_misses;
    }
    if (finite_score(prediction_error) && prediction_error >= 0.0f) {
        metrics->prediction_error_sum += prediction_error;
        ++metrics->prediction_error_samples;
    }
    std::size_t bucket = kFrameTimeBucketCount - 1;
    for (std::size_t i = 0; i + 1 < kFrameTimeBucketCount; ++i) {
        if (frame_time_us <= kFrameTimeBucketCeilingsUs[i]) {
            bucket = i;
            break;
        }
    }
    ++metrics->frame_time_buckets[bucket];
}

FbMetricsSummary fb_metrics_summarize(
    const FbMetrics& metrics, std::uint32_t target_frame_time_us) noexcept {
    FbMetricsSummary summary;
    if (metrics.frames == 0) return summary;
    summary.plain_flip_rate =
        static_cast<double>(metrics.plain_flips) / metrics.frames;
    const std::uint64_t tiles =
        metrics.neural_tiles + metrics.cache_tiles + metrics.plain_tiles;
    if (tiles != 0) {
        summary.cache_hit_rate =
            static_cast<double>(metrics.cache_tiles) / tiles;
    }
    if (metrics.prediction_error_samples != 0) {
        summary.mean_prediction_error = metrics.prediction_error_sum /
                                        metrics.prediction_error_samples;
    }
    const std::uint64_t threshold = (metrics.frames * 95 + 99) / 100;
    std::uint64_t cumulative = 0;
    for (std::size_t i = 0; i < kFrameTimeBucketCount; ++i) {
        cumulative += metrics.frame_time_buckets[i];
        if (cumulative >= threshold) {
            summary.frame_time_p95_bucket_ceiling_us =
                i + 1 < kFrameTimeBucketCount
                    ? kFrameTimeBucketCeilingsUs[i]
                    : 0xffffffffu;  // above the final ceiling
            break;
        }
    }
    summary.recommend_plain_flip =
        metrics.deadline_misses != 0 ||
        summary.frame_time_p95_bucket_ceiling_us > target_frame_time_us;
    return summary;
}

}  // namespace pne::gcn8
