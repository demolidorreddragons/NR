#include "render_config_menu.h"

#include <cstdio>
#include <cstring>
#include <limits>

namespace pne::gcn8 {
namespace {

bool store_sane(const RenderConfigStore* store) noexcept {
    return store != nullptr && store->count <= kMaxTitleRenderConfigs;
}

std::size_t find_entry(const RenderConfigStore* store,
                       std::uint64_t title_key) noexcept {
    for (std::size_t i = 0; i < store->count; ++i) {
        if (store->entries[i].title_key == title_key) return i;
    }
    return kMaxTitleRenderConfigs;
}

bool configs_equal(const TitleRenderConfig& a,
                   const TitleRenderConfig& b) noexcept {
    return a.title_key == b.title_key && a.multiplier == b.multiplier &&
           a.mode == b.mode && a.fps_target == b.fps_target &&
           a.dynamic_resolution == b.dynamic_resolution &&
           a.temporal_strength == b.temporal_strength &&
           a.tile_budget_percent == b.tile_budget_percent &&
           a.sharpness == b.sharpness && a.veil_reduction == b.veil_reduction &&
           a.vibrance == b.vibrance && a.clarity == b.clarity &&
           a.deep_blacks == b.deep_blacks &&
           a.color_temperature == b.color_temperature &&
           a.fps_counter == b.fps_counter &&
           a.frame_prediction == b.frame_prediction &&
           a.frame_generator == b.frame_generator &&
           a.temperature_display == b.temperature_display &&
           a.temperature_alert_c == b.temperature_alert_c &&
           a.bubble_style == b.bubble_style &&
           a.bubble_size_index == b.bubble_size_index;
}

TitleRenderConfig defaults_for(std::uint64_t title_key) noexcept {
    return universal_default_render_config(title_key);
}

// Plain fail-closed profile for unknown/corrupt config:
// 1x, Frame Generator off, counter off, prediction off.
TitleRenderConfig plain_for(std::uint64_t title_key) noexcept {
    TitleRenderConfig config;
    config.title_key = title_key;
    config.multiplier = kRenderMultiplierDefault;
    config.fps_counter = false;
    config.frame_prediction = false;
    config.frame_generator = FrameGeneratorMode::off;
    config.temperature_display = false;
    config.bubble_style = BubbleStyle::deep_lens;
    config.bubble_size_index = kBubbleSizeDefaultIndex;
    return config;
}

RenderMenuVerdict verdict_for(const RenderMenuState& state) noexcept {
    RenderMenuVerdict verdict;
    verdict.open = state.open;
    verdict.plain_flip = state.open;
    verdict.pending = state.pending;
    verdict.saved_config = state.saved;
    return verdict;
}

constexpr char kHeaderV6[] = "PNE_RENDER_CONFIG_V6\n";
constexpr char kHeaderV5[] = "PNE_RENDER_CONFIG_V5\n";
constexpr char kHeaderV4[] = "PNE_RENDER_CONFIG_V4\n";
constexpr char kHeaderV3[] = "PNE_RENDER_CONFIG_V3\n";
constexpr char kHeaderV2[] = "PNE_RENDER_CONFIG_V2\n";
constexpr char kHeaderV1[] = "PNE_RENDER_CONFIG_V1\n";

bool parse_u64(const char*& p, const char* end,
               std::uint64_t* out) noexcept {
    if (p >= end || *p < '0' || *p > '9') return false;
    std::uint64_t value = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        const std::uint64_t digit = static_cast<std::uint64_t>(*p - '0');
        if (value >
            (std::numeric_limits<std::uint64_t>::max() - digit) / 10) {
            return false;
        }
        value = value * 10 + digit;
        ++p;
    }
    *out = value;
    return true;
}

bool parse_field(const char*& p, const char* end, char separator,
                 std::uint64_t* out) noexcept {
    if (!parse_u64(p, end, out)) return false;
    if (p >= end || *p != separator) return false;
    ++p;
    return true;
}

std::uint8_t step_percent(std::uint8_t value, bool up,
                          std::uint8_t low) noexcept {
    if (up) return value >= 90 ? 100 : static_cast<std::uint8_t>(value + 10);
    return value <= low + 10 ? low : static_cast<std::uint8_t>(value - 10);
}

}  // namespace

std::uint32_t fps_target_frame_time_us(FpsTarget target) noexcept {
    switch (target) {
        case FpsTarget::fps30: return 33333;
        case FpsTarget::fps60: return 16667;
        case FpsTarget::unlocked: return 0;
    }
    return 0;
}

std::uint8_t bubble_size_percent(std::uint8_t index) noexcept {
    return index < kBubbleSizeCount ? kBubbleSizePercents[index] : 0;
}

std::uint32_t bubble_diameter_permille(std::uint8_t index) noexcept {
    const std::uint8_t percent = bubble_size_percent(index);
    return percent == 0
               ? 0
               : kBubbleDiameterDefaultPermille * percent / 100;
}

bool render_multiplier_valid(std::uint8_t multiplier) noexcept {
    return multiplier >= kRenderMultiplierMin &&
           multiplier <= kRenderMultiplierMax;
}

SrScale render_multiplier_max_scale(std::uint8_t multiplier) noexcept {
    if (!render_multiplier_valid(multiplier) || multiplier == 1) {
        return SrScale::fallback;
    }
    if (multiplier == 2) return SrScale::x2;
    if (multiplier <= 4) return SrScale::x4;
    if (multiplier <= 8) return SrScale::x8;
    return SrScale::x16;
}

std::uint32_t render_multiplier_cost_factor(
    std::uint8_t multiplier) noexcept {
    if (!render_multiplier_valid(multiplier) || multiplier == 1) return 0;
    const std::uint32_t m = multiplier;
    return (m * m + 3) / 4;
}

TitleRenderConfig universal_default_render_config(
    std::uint64_t title_key) noexcept {
    // Field defaults already are the universal profile; spell
    // the load-bearing ones out so the intent survives edits.
    TitleRenderConfig config;
    config.title_key = title_key;
    config.multiplier = kUniversalDefaultMultiplier;
    config.mode = RenderMode::balanced;
    config.dynamic_resolution = true;
    config.frame_prediction = true;
    config.frame_generator = FrameGeneratorMode::automatic;
    config.fps_counter = true;
    config.temperature_display = true;
    config.temperature_alert_c = kTemperatureAlertDefaultC;
    config.bubble_style = BubbleStyle::deep_lens;
    config.bubble_size_index = kBubbleSizeDefaultIndex;
    return config;
}

bool title_render_config_valid(const TitleRenderConfig& c) noexcept {
    return c.title_key != 0 && render_multiplier_valid(c.multiplier) &&
           static_cast<std::uint8_t>(c.mode) <=
               static_cast<std::uint8_t>(RenderMode::quality) &&
           static_cast<std::uint8_t>(c.fps_target) <=
               static_cast<std::uint8_t>(FpsTarget::unlocked) &&
           c.temporal_strength <= 100 &&
           c.tile_budget_percent >= 10 && c.tile_budget_percent <= 100 &&
           c.sharpness <= 100 && c.veil_reduction <= 100 &&
           c.vibrance <= 100 && c.clarity <= 100 &&
           c.deep_blacks <= 100 && c.color_temperature >= -100 &&
           c.color_temperature <= 100 &&
           static_cast<std::uint8_t>(c.frame_generator) <=
               static_cast<std::uint8_t>(FrameGeneratorMode::automatic) &&
           c.temperature_alert_c >= kTemperatureAlertMinC &&
           c.temperature_alert_c <= kTemperatureAlertMaxC &&
           static_cast<std::uint8_t>(c.bubble_style) <
               static_cast<std::uint8_t>(BubbleStyle::count) &&
           c.bubble_size_index < kBubbleSizeCount;
}

TitleRenderConfig render_config_for_title(
    const RenderConfigStore* store, std::uint64_t title_key) noexcept {
    if (!store_sane(store) || title_key == 0) {
        return plain_for(title_key);
    }
    const std::size_t i = find_entry(store, title_key);
    if (i >= store->count) {
        // No saved profile: universal default for any game.
        return defaults_for(title_key);
    }
    if (!title_render_config_valid(store->entries[i])) {
        return plain_for(title_key);
    }
    return store->entries[i];
}

bool render_config_set(RenderConfigStore* store,
                       const TitleRenderConfig& config, bool* changed) noexcept {
    if (changed != nullptr) *changed = false;
    if (!store_sane(store) || !title_render_config_valid(config)) {
        return false;
    }
    const std::size_t i = find_entry(store, config.title_key);
    if (i < store->count) {
        if (changed != nullptr) {
            *changed = !configs_equal(store->entries[i], config);
        }
        store->entries[i] = config;
        return true;
    }
    if (store->count >= kMaxTitleRenderConfigs) return false;
    store->entries[store->count++] = config;
    if (changed != nullptr) {
        *changed = !configs_equal(defaults_for(config.title_key), config);
    }
    return true;
}

bool render_config_set(RenderConfigStore* store, std::uint64_t title_key,
                       std::uint8_t multiplier, bool* changed) noexcept {
    TitleRenderConfig config = render_config_for_title(store, title_key);
    config.multiplier = multiplier;
    return render_config_set(store, config, changed);
}

bool render_config_reset(RenderConfigStore* store,
                         std::uint64_t title_key, bool* changed) noexcept {
    if (changed != nullptr) *changed = false;
    if (!store_sane(store) || title_key == 0) return false;
    const std::size_t i = find_entry(store, title_key);
    if (i >= store->count) return true;
    if (changed != nullptr) {
        *changed = !configs_equal(store->entries[i],
                                  defaults_for(title_key));
    }
    for (std::size_t k = i + 1; k < store->count; ++k) {
        store->entries[k - 1] = store->entries[k];
    }
    --store->count;
    store->entries[store->count] = TitleRenderConfig{};
    return true;
}

std::size_t render_config_store_serialize(
    const RenderConfigStore* store, char* out,
    std::size_t capacity) noexcept {
    if (out != nullptr && capacity > 0) out[0] = '\0';
    if (!store_sane(store)) return 0;
    char scratch[sizeof(kHeaderV6) + kMaxTitleRenderConfigs * 128];
    int n = std::snprintf(scratch, sizeof(scratch), "%s", kHeaderV6);
    if (n < 0) return 0;
    std::size_t used = static_cast<std::size_t>(n);
    for (std::size_t i = 0; i < store->count; ++i) {
        const TitleRenderConfig& e = store->entries[i];
        if (!title_render_config_valid(e)) return 0;
        n = std::snprintf(
            scratch + used, sizeof(scratch) - used,
            "%llu %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n",
            static_cast<unsigned long long>(e.title_key),
            static_cast<unsigned>(e.multiplier),
            static_cast<unsigned>(e.mode),
            static_cast<unsigned>(e.fps_target),
            e.dynamic_resolution ? 1u : 0u,
            static_cast<unsigned>(e.temporal_strength),
            static_cast<unsigned>(e.tile_budget_percent),
            static_cast<unsigned>(e.sharpness),
            static_cast<unsigned>(e.veil_reduction),
            static_cast<unsigned>(e.vibrance),
            static_cast<unsigned>(e.clarity),
            static_cast<unsigned>(e.deep_blacks),
            static_cast<unsigned>(e.color_temperature + 100),
            e.fps_counter ? 1u : 0u, e.frame_prediction ? 1u : 0u,
            static_cast<unsigned>(e.frame_generator),
            e.temperature_display ? 1u : 0u,
            static_cast<unsigned>(e.temperature_alert_c),
            static_cast<unsigned>(e.bubble_style),
            static_cast<unsigned>(e.bubble_size_index));
        if (n < 0 || static_cast<std::size_t>(n) >= sizeof(scratch) - used) {
            return 0;
        }
        used += static_cast<std::size_t>(n);
    }
    const std::size_t needed = used + 1;
    if (out == nullptr || capacity < needed) return needed;
    std::memcpy(out, scratch, needed);
    return needed;
}

bool render_config_store_deserialize(RenderConfigStore* store,
                                     const char* text,
                                     std::size_t length) noexcept {
    if (store == nullptr) return false;
    *store = RenderConfigStore{};
    if (text == nullptr) return false;
    const char* p = text;
    const char* end = text + length;
    int version = 1;
    if (length >= sizeof(kHeaderV6) - 1 &&
        std::memcmp(p, kHeaderV6, sizeof(kHeaderV6) - 1) == 0) {
        version = 6;
        p += sizeof(kHeaderV6) - 1;
    } else if (length >= sizeof(kHeaderV5) - 1 &&
        std::memcmp(p, kHeaderV5, sizeof(kHeaderV5) - 1) == 0) {
        version = 5;
        p += sizeof(kHeaderV5) - 1;
    } else if (length >= sizeof(kHeaderV4) - 1 &&
        std::memcmp(p, kHeaderV4, sizeof(kHeaderV4) - 1) == 0) {
        version = 4;
        p += sizeof(kHeaderV4) - 1;
    } else if (length >= sizeof(kHeaderV3) - 1 &&
        std::memcmp(p, kHeaderV3, sizeof(kHeaderV3) - 1) == 0) {
        version = 3;
        p += sizeof(kHeaderV3) - 1;
    } else if (length >= sizeof(kHeaderV2) - 1 &&
               std::memcmp(p, kHeaderV2, sizeof(kHeaderV2) - 1) == 0) {
        version = 2;
        p += sizeof(kHeaderV2) - 1;
    } else if (length >= sizeof(kHeaderV1) - 1 &&
               std::memcmp(p, kHeaderV1, sizeof(kHeaderV1) - 1) == 0) {
        p += sizeof(kHeaderV1) - 1;
    } else {
        return false;
    }
    RenderConfigStore parsed;
    while (p < end) {
        std::uint64_t fields[20] = {};
        const int field_count =
            version == 6 ? 20 : version == 5 ? 19 : version == 4 ? 18 : version == 3 ? 15 : version == 2 ? 10 : 2;
        for (int f = 0; f < field_count; ++f) {
            const char separator = f + 1 == field_count ? '\n' : ' ';
            if (!parse_field(p, end, separator, &fields[f])) return false;
        }
        TitleRenderConfig config = defaults_for(fields[0]);
        config.multiplier = static_cast<std::uint8_t>(fields[1]);
        if (fields[1] > kRenderMultiplierMax) return false;
        if (version >= 2) {
            if (fields[2] > 2 || fields[3] > 2 || fields[4] > 1 ||
                fields[5] > 100 || fields[6] > 100 || fields[7] > 100 ||
                (version == 2 && (fields[8] > 1 || fields[9] > 1))) {
                return false;
            }
            config.mode = static_cast<RenderMode>(fields[2]);
            config.fps_target = static_cast<FpsTarget>(fields[3]);
            config.dynamic_resolution = fields[4] != 0;
            config.temporal_strength = static_cast<std::uint8_t>(fields[5]);
            config.tile_budget_percent =
                static_cast<std::uint8_t>(fields[6]);
            config.sharpness = static_cast<std::uint8_t>(fields[7]);
            if (version >= 3) {
                if (fields[8] > 100 || fields[9] > 100 ||
                    fields[10] > 100 || fields[11] > 100 ||
                    fields[12] > 200 || fields[13] > 1 ||
                    fields[14] > 1 ||
                    (version >= 4 &&
                     (fields[15] > 2 || fields[16] > 1 ||
                      fields[17] < kTemperatureAlertMinC ||
                      fields[17] > kTemperatureAlertMaxC ||
                      (version >= 5 &&
                       (fields[18] >= static_cast<std::uint64_t>(
                            BubbleStyle::count) ||
                        (version == 6 &&
                         fields[19] >= kBubbleSizeCount)))))) {
                    return false;
                }
                config.veil_reduction = static_cast<std::uint8_t>(fields[8]);
                config.vibrance = static_cast<std::uint8_t>(fields[9]);
                config.clarity = static_cast<std::uint8_t>(fields[10]);
                config.deep_blacks =
                    static_cast<std::uint8_t>(fields[11]);
                config.color_temperature = static_cast<std::int8_t>(
                    static_cast<int>(fields[12]) - 100);
                config.fps_counter = fields[13] != 0;
                config.frame_prediction = fields[14] != 0;
                if (version >= 4) {
                    config.frame_generator =
                        static_cast<FrameGeneratorMode>(fields[15]);
                    config.temperature_display = fields[16] != 0;
                    config.temperature_alert_c =
                        static_cast<std::uint8_t>(fields[17]);
                }
                if (version >= 5) {
                    config.bubble_style =
                        static_cast<BubbleStyle>(fields[18]);
                }
                if (version == 6) {
                    config.bubble_size_index =
                        static_cast<std::uint8_t>(fields[19]);
                }
                // Older versions: absent fields take the
                // universal default already in `config`
                // (deep lens before V5, default size
                // before V6).
            } else {
                config.fps_counter = fields[8] != 0;
                config.frame_prediction = fields[9] != 0;
            }
        }
        if (!title_render_config_valid(config) ||
            find_entry(&parsed, config.title_key) < parsed.count ||
            !render_config_set(&parsed, config)) {
            return false;
        }
    }
    *store = parsed;
    return true;
}

bool render_menu_open(RenderMenuState* state,
                      const RenderConfigStore* store,
                      std::uint64_t title_key) noexcept {
    if (state == nullptr) return false;
    *state = RenderMenuState{};
    if (!store_sane(store) || title_key == 0) return false;
    state->open = true;
    state->title_key = title_key;
    state->row = RenderMenuRow::multiplier;
    state->pending = render_config_for_title(store, title_key);
    state->saved = state->pending;
    return true;
}

RenderMenuVerdict render_menu_update(RenderMenuState* state,
                                     RenderConfigStore* store,
                                     RenderMenuAction action) noexcept {
    if (state == nullptr) {
        RenderMenuVerdict verdict;
        verdict.plain_flip = true;
        return verdict;
    }
    if (!state->open) return verdict_for(*state);
    if (state->title_key == 0 || !store_sane(store) ||
        !title_render_config_valid(state->pending) ||
        !title_render_config_valid(state->saved) ||
        state->pending.title_key != state->title_key ||
        state->saved.title_key != state->title_key ||
        static_cast<std::uint8_t>(state->row) >=
            static_cast<std::uint8_t>(RenderMenuRow::count)) {
        *state = RenderMenuState{};
        RenderMenuVerdict verdict = verdict_for(*state);
        verdict.plain_flip = true;
        verdict.flush_temporal_cache = true;
        return verdict;
    }

    RenderMenuVerdict extra;
    TitleRenderConfig& pending = state->pending;
    const bool right = action == RenderMenuAction::right;
    const bool left = action == RenderMenuAction::left;
    switch (action) {
        case RenderMenuAction::none:
            break;
        case RenderMenuAction::up:
        case RenderMenuAction::down: {
            constexpr auto count =
                static_cast<std::uint8_t>(RenderMenuRow::count);
            const auto row = static_cast<std::uint8_t>(state->row);
            state->row = static_cast<RenderMenuRow>(
                action == RenderMenuAction::down
                    ? (row + 1) % count
                    : (row + count - 1) % count);
            break;
        }
        case RenderMenuAction::left:
        case RenderMenuAction::right:
            switch (state->row) {
                case RenderMenuRow::multiplier:
                    if (right && pending.multiplier < kRenderMultiplierMax) {
                        ++pending.multiplier;
                    } else if (left &&
                               pending.multiplier > kRenderMultiplierMin) {
                        --pending.multiplier;
                    }
                    break;
                case RenderMenuRow::mode: {
                    const int mode = static_cast<int>(pending.mode);
                    pending.mode = static_cast<RenderMode>(
                        (mode + (right ? 1 : 2)) % 3);
                    break;
                }
                case RenderMenuRow::fps_target: {
                    const int fps = static_cast<int>(pending.fps_target);
                    pending.fps_target = static_cast<FpsTarget>(
                        (fps + (right ? 1 : 2)) % 3);
                    break;
                }
                case RenderMenuRow::dynamic_resolution:
                    pending.dynamic_resolution = !pending.dynamic_resolution;
                    break;
                case RenderMenuRow::temporal_strength:
                    pending.temporal_strength =
                        step_percent(pending.temporal_strength, right, 0);
                    break;
                case RenderMenuRow::tile_budget:
                    pending.tile_budget_percent =
                        step_percent(pending.tile_budget_percent, right, 10);
                    break;
                case RenderMenuRow::sharpness:
                    pending.sharpness =
                        step_percent(pending.sharpness, right, 0);
                    break;
                case RenderMenuRow::veil_reduction:
                    pending.veil_reduction = step_percent(pending.veil_reduction, right, 0);
                    break;
                case RenderMenuRow::vibrance:
                    pending.vibrance =
                        step_percent(pending.vibrance, right, 0);
                    break;
                case RenderMenuRow::clarity:
                    pending.clarity =
                        step_percent(pending.clarity, right, 0);
                    break;
                case RenderMenuRow::deep_blacks:
                    pending.deep_blacks =
                        step_percent(pending.deep_blacks, right, 0);
                    break;
                case RenderMenuRow::color_temperature:
                    pending.color_temperature = static_cast<std::int8_t>(
                        pending.color_temperature +
                        (right ? 10 : -10) > 100
                            ? 100
                            : pending.color_temperature +
                                      (right ? 10 : -10) <
                                  -100
                              ? -100
                              : pending.color_temperature +
                                    (right ? 10 : -10));
                    break;
                case RenderMenuRow::image_enhance_preset:
                    break;  // confirm applies the preset
                case RenderMenuRow::fps_counter:
                    pending.fps_counter = !pending.fps_counter;
                    break;
                case RenderMenuRow::frame_prediction:
                    pending.frame_prediction = !pending.frame_prediction;
                    break;
                case RenderMenuRow::frame_generator: {
                    const int fg =
                        static_cast<int>(pending.frame_generator);
                    pending.frame_generator =
                        static_cast<FrameGeneratorMode>(
                            (fg + (right ? 1 : 2)) % 3);
                    break;
                }
                case RenderMenuRow::temperature_display:
                    pending.temperature_display =
                        !pending.temperature_display;
                    break;
                case RenderMenuRow::temperature_alert: {
                    const int alert = pending.temperature_alert_c +
                                      (right ? 5 : -5);
                    pending.temperature_alert_c =
                        static_cast<std::uint8_t>(
                            alert < kTemperatureAlertMinC
                                ? kTemperatureAlertMinC
                                : alert > kTemperatureAlertMaxC
                                      ? kTemperatureAlertMaxC
                                      : alert);
                    break;
                }
                case RenderMenuRow::bubble_style: {
                    const int style =
                        static_cast<int>(pending.bubble_style);
                    constexpr int kStyles =
                        static_cast<int>(BubbleStyle::count);
                    pending.bubble_style = static_cast<BubbleStyle>(
                        (style + (right ? 1 : kStyles - 1)) % kStyles);
                    break;
                }
                case RenderMenuRow::bubble_size:
                    pending.bubble_size_index =
                        static_cast<std::uint8_t>(
                            (pending.bubble_size_index +
                             (right ? 1 : kBubbleSizeCount - 1)) %
                            kBubbleSizeCount);
                    break;
                case RenderMenuRow::reset_default:
                case RenderMenuRow::close:
                case RenderMenuRow::count:
                    break;
            }
            break;
        case RenderMenuAction::confirm:
            if (state->row == RenderMenuRow::close) {
                state->pending = state->saved;
                state->open = false;
                break;
            }
            if (state->row == RenderMenuRow::reset_default) {
                state->pending = defaults_for(state->title_key);
            }
            if (state->row == RenderMenuRow::image_enhance_preset) {
                apply_image_enhance_preset(&state->pending);
            }
            {
                bool changed = false;
                if (render_config_set(store, state->pending, &changed)) {
                    extra.saved = true;
                    extra.flush_temporal_cache = changed;
                    state->saved = state->pending;
                }
            }
            break;
        case RenderMenuAction::back:
            state->pending = state->saved;
            state->open = false;
            break;
    }
    RenderMenuVerdict result = verdict_for(*state);
    result.saved = extra.saved;
    result.flush_temporal_cache = extra.flush_temporal_cache;
    return result;
}

void apply_image_enhance_preset(TitleRenderConfig* config) noexcept {
    if (config == nullptr) return;
    config->veil_reduction = 25;
    config->vibrance = 35;
    config->clarity = 40;
    config->deep_blacks = 25;
    config->color_temperature = 0;
}

ImageEnhanceSettings image_enhance_settings(
    const TitleRenderConfig& config) noexcept {
    ImageEnhanceSettings settings;
    if (!title_render_config_valid(config)) return settings;
    settings.veil_reduction = config.veil_reduction;
    settings.vibrance = config.vibrance;
    settings.clarity = config.clarity;
    settings.deep_blacks = config.deep_blacks;
    settings.color_temperature = config.color_temperature;
    settings.enabled = config.veil_reduction > 0 || config.vibrance > 0 ||
                       config.clarity > 0 || config.deep_blacks > 0 ||
                       config.color_temperature != 0;
    settings.saturation_gain =
        1.0f + 0.6f * static_cast<float>(config.vibrance) / 100.0f;
    if (config.vibrance > 0) {
        settings.skin_protection = 0.7f;
        settings.hud_protection = 0.8f;
    }
    settings.temperature_shift_k =
        static_cast<std::int32_t>(config.color_temperature) * 20;
    const std::uint32_t temp = config.color_temperature < 0
                                   ? static_cast<std::uint32_t>(
                                         -config.color_temperature)
                                   : config.color_temperature;
    settings.cost_percent = (config.veil_reduction + config.vibrance +
                             config.clarity + config.deep_blacks + temp) /
                            10;
    return settings;
}

void dynamic_resolution_init(DynamicResolutionState* state,
                             const TitleRenderConfig& config) noexcept {
    if (state == nullptr) return;
    state->current_multiplier =
        title_render_config_valid(config) ? config.multiplier
                                          : kRenderMultiplierDefault;
    state->good_streak = 0;
}

DynamicResolutionVerdict dynamic_resolution_update(
    DynamicResolutionState* state, const TitleRenderConfig& config,
    std::uint32_t frame_time_us, bool deadline_missed,
    bool budget_saturated) noexcept {
    DynamicResolutionVerdict verdict;
    if (state == nullptr || !title_render_config_valid(config)) {
        if (state != nullptr) {
            state->current_multiplier = kRenderMultiplierDefault;
            state->good_streak = 0;
        }
        return verdict;  // effective 1x: fail closed
    }
    if (!render_multiplier_valid(state->current_multiplier) ||
        state->current_multiplier > config.multiplier) {
        state->current_multiplier = config.multiplier;
        state->good_streak = 0;
    }
    const std::uint32_t target =
        fps_target_frame_time_us(config.fps_target);
    verdict.within_pacing_target =
        frame_time_us != 0 && (target == 0 || frame_time_us <= target);
    const std::uint8_t before = state->current_multiplier;

    if (!config.dynamic_resolution) {
        state->current_multiplier = config.multiplier;
        state->good_streak = 0;
    } else {
        const bool bad = deadline_missed || budget_saturated ||
                         frame_time_us == 0 ||
                         (target != 0 && frame_time_us > target);
        if (bad) {
            if (state->current_multiplier > kRenderMultiplierMin) {
                --state->current_multiplier;
            }
            state->good_streak = 0;
        } else {
            const bool comfortable =
                target == 0 || frame_time_us <= target * 85 / 100;
            if (comfortable &&
                state->current_multiplier < config.multiplier) {
                if (++state->good_streak >= 60) {
                    ++state->current_multiplier;
                    state->good_streak = 0;
                }
            } else {
                state->good_streak = 0;
            }
        }
    }
    verdict.effective_multiplier = state->current_multiplier;
    verdict.changed = state->current_multiplier != before;
    verdict.flush_temporal_cache = verdict.changed;
    return verdict;
}

FpsOverlay fps_counter_update(FpsCounterState* state,
                              const TitleRenderConfig& config,
                              std::uint32_t frame_time_us) noexcept {
    return fps_counter_update(state, config, frame_time_us,
                              TemperatureSample{});
}

FpsOverlay fps_counter_update(FpsCounterState* state,
                              const TitleRenderConfig& config,
                              std::uint32_t frame_time_us,
                              const TemperatureSample& temperature) noexcept {
    FpsOverlay overlay;
    overlay.target_frame_time_us =
        fps_target_frame_time_us(config.fps_target);
    if (!title_render_config_valid(config) || !config.fps_counter) {
        return overlay;  // hidden: counter off / invalid config
    }
    overlay.temperature_display = config.temperature_display;
    overlay.bubble_style = config.bubble_style;
    overlay.diameter_permille =
        bubble_diameter_permille(config.bubble_size_index);
    if (config.temperature_display &&
        temperature_sample_valid(temperature)) {
        overlay.temperature_known = true;
        overlay.temperature_c_x10 = temperature.celsius_x10;
        overlay.temperature_alert =
            temperature.celsius_x10 >=
            static_cast<std::int32_t>(config.temperature_alert_c) * 10;
    }
    // Enabled: the round badge is always pinned top-left, even
    // before the first valid timing sample (fps reads 0).
    overlay.visible = true;
    if (state == nullptr || frame_time_us == 0) {
        if (state != nullptr && frame_time_us == 0) {
            state->ema_frame_time_us = 0;
            state->frames = 0;
        }
        return overlay;
    }
    if (state->ema_frame_time_us == 0) {
        state->ema_frame_time_us = frame_time_us;
    } else {
        state->ema_frame_time_us =
            (state->ema_frame_time_us * 7 + frame_time_us) / 8;
    }
    ++state->frames;
    overlay.visible = true;
    overlay.frame_time_us = state->ema_frame_time_us;
    overlay.fps_x10 = static_cast<std::uint32_t>(
        10000000ull / state->ema_frame_time_us);
    overlay.within_target = overlay.target_frame_time_us == 0 ||
                            overlay.frame_time_us <=
                                overlay.target_frame_time_us;
    return overlay;
}

EffectiveRenderConfig resolve_render_config(
    const FbAdapterConfig& base, const TitleRenderConfig& title,
    const NeuralToggleState& toggle, bool menu_open,
    std::uint8_t effective_multiplier) noexcept {
    EffectiveRenderConfig effective;
    effective.adapter = base;
    const bool config_ok = title_render_config_valid(title);
    effective.multiplier =
        config_ok && render_multiplier_valid(effective_multiplier) &&
                effective_multiplier <= title.multiplier
            ? effective_multiplier
            : kRenderMultiplierDefault;
    effective.max_scale =
        render_multiplier_max_scale(effective.multiplier);
    effective.cost_factor =
        render_multiplier_cost_factor(effective.multiplier);
    effective.target_frame_time_us =
        config_ok ? fps_target_frame_time_us(title.fps_target) : 0;
    effective.fps_counter_visible = config_ok && title.fps_counter;
    effective.temperature_display =
        config_ok && title.temperature_display;
    effective.bubble_style =
        config_ok ? title.bubble_style : BubbleStyle::deep_lens;
    effective.bubble_size_index =
        config_ok ? title.bubble_size_index
                  : kBubbleSizeDefaultIndex;
    effective.bubble_diameter_permille =
        bubble_diameter_permille(effective.bubble_size_index);
    if (config_ok) {
        effective.temperature_alert_c_x10 =
            static_cast<std::int32_t>(title.temperature_alert_c) * 10;
    }

    const bool allowed = config_ok && toggle.enabled && !menu_open &&
                         effective.multiplier > kRenderMultiplierMin;
    if (!allowed) {
        effective.adapter.schedule.budget = 0;
        effective.adapter.schedule.max_scale = SrScale::fallback;
        effective.max_scale = SrScale::fallback;
        effective.cost_factor = 0;
        return effective;
    }

    // Mode preset + per-title tile budget.
    std::uint32_t mode_budget_percent = 100;
    float min_importance = 0.05f;
    SrScale mode_cap = SrScale::x16;
    std::uint64_t reserve = base.deadline_reserve_us;
    switch (title.mode) {
        case RenderMode::performance:
            mode_budget_percent = 60;
            min_importance = 0.15f;
            mode_cap = SrScale::x4;
            reserve = reserve * 2;
            break;
        case RenderMode::balanced:
            break;
        case RenderMode::quality:
            min_importance = 0.02f;
            reserve = reserve / 2;
            break;
    }
    const std::uint64_t budget =
        static_cast<std::uint64_t>(base.schedule.budget) *
        title.tile_budget_percent / 100 * mode_budget_percent / 100;
    // Sharpness (+0.5%/point) and image-enhance pass costs.
    const ImageEnhanceSettings enhance = image_enhance_settings(title);
    const std::uint64_t scaled_cost =
        static_cast<std::uint64_t>(base.cost_per_budget_unit_us) *
        effective.cost_factor *
        (100 + title.sharpness / 2 + enhance.cost_percent) / 100;
    if (budget == 0 || reserve > std::numeric_limits<std::uint32_t>::max() ||
        scaled_cost > std::numeric_limits<std::uint32_t>::max() ||
        scaled_cost == 0) {
        effective.adapter.schedule.budget = 0;
        effective.adapter.schedule.max_scale = SrScale::fallback;
        effective.max_scale = SrScale::fallback;
        effective.cost_factor = 0;
        return effective;
    }
    effective.adapter.schedule.budget = static_cast<std::uint32_t>(budget);
    effective.adapter.schedule.min_importance = min_importance;
    effective.adapter.deadline_reserve_us =
        static_cast<std::uint32_t>(reserve);
    effective.adapter.cost_per_budget_unit_us =
        static_cast<std::uint32_t>(scaled_cost);
    effective.adapter.max_cache_age_frames =
        static_cast<std::uint64_t>(title.temporal_strength) * 16 / 100;
    effective.adapter.target_frame_time_us =
        effective.target_frame_time_us != 0
            ? effective.target_frame_time_us
            : base.target_frame_time_us;

    SrScale cap = effective.max_scale;
    if (static_cast<std::uint8_t>(mode_cap) <
        static_cast<std::uint8_t>(cap)) {
        cap = mode_cap;
    }
    if (static_cast<std::uint8_t>(base.schedule.max_scale) <
        static_cast<std::uint8_t>(cap)) {
        cap = base.schedule.max_scale;
    }
    effective.max_scale = cap;
    effective.adapter.schedule.max_scale = cap;
    effective.sharpness = title.sharpness;
    effective.image_enhance = enhance;
    effective.prediction_enabled = title.frame_prediction;
    effective.frame_generator = title.frame_generator;
    effective.neural_allowed = true;
    effective.plain_flip = false;
    return effective;
}

EffectiveRenderConfig resolve_render_config(
    const FbAdapterConfig& base, const TitleRenderConfig& title,
    const NeuralToggleState& toggle, bool menu_open) noexcept {
    return resolve_render_config(base, title, toggle, menu_open,
                                 title.multiplier);
}

FrameGeneratorConfig frame_generator_config_for(
    const EffectiveRenderConfig& effective,
    std::uint32_t cost_per_generated_frame_us) noexcept {
    FrameGeneratorConfig config;
    config.mode = effective.plain_flip || !effective.neural_allowed
                      ? FrameGeneratorMode::off
                      : effective.frame_generator;
    config.temperature_limit_c_x10 =
        effective.temperature_alert_c_x10;
    config.cost_per_generated_frame_us = cost_per_generated_frame_us;
    return config;
}

PredictionPlan resolve_prediction_plan(
    const EffectiveRenderConfig& effective,
    const TitleRenderConfig& title, float prediction_confidence,
    bool scene_cut) noexcept {
    PredictionPlan plan;
    plan.schedule.budget = 0;
    plan.schedule.max_scale = SrScale::fallback;
    if (!effective.neural_allowed || effective.plain_flip ||
        !effective.prediction_enabled || !title.frame_prediction ||
        scene_cut || !(prediction_confidence == prediction_confidence) || prediction_confidence - prediction_confidence != 0.0f ||
        prediction_confidence <= 0.0f || prediction_confidence > 1.0f) {
        return plan;
    }
    const std::uint32_t budget = static_cast<std::uint32_t>(
        effective.adapter.schedule.budget / 2 * prediction_confidence);
    if (budget == 0) return plan;
    plan.enabled = true;
    plan.schedule.budget = budget;
    plan.schedule.max_scale = effective.max_scale;
    plan.schedule.min_importance =
        effective.adapter.schedule.min_importance < 0.10f
            ? 0.10f
            : effective.adapter.schedule.min_importance;
    return plan;
}

}  // namespace pne::gcn8
