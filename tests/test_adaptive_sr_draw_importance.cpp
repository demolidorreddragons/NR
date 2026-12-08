// Host tests for draw-metadata -> tile importance accumulation.
#include <cassert>
#include <cstdint>
#include <cstdio>

#include "adaptive_sr_draw_importance.h"

using namespace pne::gcn8;

static SrDrawSample draw(float x0, float y0, float x1, float y1,
                         std::uint32_t tex = 0) {
    SrDrawSample d;
    d.x0 = x0; d.y0 = y0; d.x1 = x1; d.y1 = y1;
    d.texture_max_dim = tex;
    return d;
}

int main() {
    // Fullscreen textured draw covers every tile.
    {
        SrTileInput tiles[4] = {};
        SrDrawSample draws[1] = {draw(0, 0, 1, 1, 1024)};
        assert(accumulate_draw_importance(draws, 1, 2, 2, tiles) ==
               SrDrawError::none);
        for (auto& t : tiles) assert(t.visibility == 1.0f);
        assert(tiles[0].detail > 0.9f);
    }

    // Small detailed draw only lights its own tile.
    {
        SrTileInput tiles[4] = {};
        SrDrawSample draws[1] = {draw(0.6f, 0.6f, 0.9f, 0.9f, 2048)};
        assert(accumulate_draw_importance(draws, 1, 2, 2, tiles) ==
               SrDrawError::none);
        assert(tiles[3].visibility > 0.3f);
        assert(tiles[3].detail > tiles[0].detail);
        assert(tiles[0].visibility == 0.0f);
    }

    // HUD gets visibility but no detail credit (native-res UI).
    {
        SrTileInput tiles[1] = {};
        SrDrawSample draws[1] = {draw(0, 0, 1, 0.2f, 2048)};
        draws[0].hud = true;
        assert(accumulate_draw_importance(draws, 1, 1, 1, tiles) ==
               SrDrawError::none);
        assert(tiles[0].visibility > 0.0f);
        assert(tiles[0].detail == 0.0f);
    }

    // Transparent and stretched-texture draws score lower detail.
    {
        SrTileInput opaque[1] = {}, transparent[1] = {}, stretched[1] = {};
        SrDrawSample a[1] = {draw(0, 0, 0.5f, 0.5f, 1024)};
        SrDrawSample b[1] = {draw(0, 0, 0.5f, 0.5f, 1024)};
        b[0].transparent = true;
        SrDrawSample c[1] = {draw(0, 0, 1, 1, 128)};
        accumulate_draw_importance(a, 1, 1, 1, opaque);
        accumulate_draw_importance(b, 1, 1, 1, transparent);
        accumulate_draw_importance(c, 1, 1, 1, stretched);
        assert(transparent[0].detail < opaque[0].detail);
        assert(stretched[0].detail < opaque[0].detail);
    }

    // Empty/inverted/out-of-range draws are ignored, not fatal.
    {
        SrTileInput tiles[1] = {};
        SrDrawSample draws[3] = {draw(0.5f, 0.5f, 0.5f, 0.9f, 1024),
                                 draw(0.9f, 0.9f, 0.1f, 0.1f, 1024),
                                 draw(-1, -1, 2, 2, 1024)};
        assert(accumulate_draw_importance(draws, 3, 1, 1, tiles) ==
               SrDrawError::none);
        assert(tiles[0].visibility == 1.0f);  // only the clamped one
    }

    // Cache flags survive accumulation; motion propagates.
    {
        SrTileInput tiles[1] = {};
        tiles[0].cache_valid = true;
        SrDrawSample draws[1] = {draw(0, 0, 1, 1, 1024)};
        draws[0].motion = 0.8f;
        accumulate_draw_importance(draws, 1, 1, 1, tiles);
        assert(tiles[0].cache_valid);
        assert(tiles[0].motion > 0.7f);
    }

    // Error paths fail closed.
    {
        SrTileInput tiles[1] = {};
        assert(accumulate_draw_importance(nullptr, 1, 1, 1, tiles) ==
               SrDrawError::null_draws);
        assert(accumulate_draw_importance(nullptr, 0, 1, 1, nullptr) ==
               SrDrawError::null_tiles);
        assert(accumulate_draw_importance(nullptr, 0, 0, 1, tiles) ==
               SrDrawError::bad_grid);
        assert(accumulate_draw_importance(nullptr, 0, 100, 100, tiles) ==
               SrDrawError::too_many_tiles);
    }

    std::printf("adaptive_sr_draw_importance: all tests passed\n");
    return 0;
}
