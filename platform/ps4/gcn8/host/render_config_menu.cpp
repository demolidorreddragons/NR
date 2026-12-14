#include "render_config_menu.h"

#include <cstdio>
#include <cstring>
#include <limits>

namespace pne::gcn8 {
namespace {

// Percent fields are 0..100 (tile budget has a higher floor).
constexpr std::uint8_t kPercentMax = 100;
constexpr std::uint8_t kPercentStep = 10;
constexpr std::uint8_t kTileBudgetMinPercent = 10;
constexpr std::uint32_t kPercentDenominator = 100;

// Color temperature is -100 (cool) .. +100 (warm), stored offset by
// +100 in the serialized form so every field stays unsigned.
constexpr int kColorTemperatureMin = -100;
constexpr int kColorTemperatureMax = 100;
constexpr int kColorTemperatureStep = 10;
constexpr int kColorTemperatureSerializedOffset = 100;
constexpr std::uint64_t kColorTemperatureSerializedMax = 200;

constexpr int kTemperatureAlertStepC = 5;
constexpr std::int32_t kTenthsPerDegree = 10;

constexpr std::uint32_t kFrameTime30FpsUs = 33333;
constexpr std::uint32_t kFrameTime60FpsUs = 16667;

// Serialized store: V10 has 22 fields (effects switch last,
// same layout as V9; the version bump marks the one-time
// Minimal White theme migration as done). V8 has 21 fields
// per entry (menu theme last, in Deniz's exact theme
// order); V7 also has 21 but its theme values used the old
// order. Any pre-V10 theme migrates once to Minimal White
// on load (other settings preserved); older versions have
// fewer fields, absent ones taking the universal default.
constexpr int kMaxSerializedFields = 22;
constexpr std::size_t kSerializedEntryScratchBytes = 128;
constexpr std::uint64_t kSerializedBoolMax = 1;

int clamp_int(int value, int low, int high) noexcept {
    return value < low ? low : value > high ? high : value;
}

bool percent_valid(std::uint8_t value) noexcept {
    return value <= kPercentMax;
}

// Next/previous value of a small enum, wrapping around `count` values.
template <typename Enum>
Enum cycle_enum(Enum value, bool right, int count) noexcept {
    const int current = static_cast<int>(value);
    return static_cast<Enum>((current + (right ? 1 : count - 1)) % count);
}

bool store_sane(const RenderConfigStore* store) noexcept {
    if (store == nullptr || store->count > kMaxTitleRenderConfigs) {
        return false;
    }
    // Duplicate title keys are an insane store: first-match
    // lookup would shadow one entry, reset would resurrect
    // the other, and serialize would emit text deserialize
    // rejects. Fail closed everywhere instead.
    for (std::size_t i = 0; i < store->count; ++i) {
        for (std::size_t k = i + 1; k < store->count; ++k) {
            if (store->entries[i].title_key ==
                store->entries[k].title_key) {
                return false;
            }
        }
    }
    return true;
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
           a.bubble_size_index == b.bubble_size_index &&
           a.menu_theme == b.menu_theme &&
           a.effects_enabled == b.effects_enabled;
}

// Plain fail-closed profile for unknown/corrupt config:
// 1x, Frame Generator off, counter off, prediction off.
TitleRenderConfig plain_for(std::uint64_t title_key) noexcept {
    TitleRenderConfig config;
    config.title_key = title_key;
    config.multiplier = kRenderMultiplierDefault;
    // Effects OFF is the marker that makes this profile
    // plain in resolve_render_config: a corrupt/unknown
    // config must never resolve to neural work.
    config.effects_enabled = false;
    config.dynamic_resolution = false;
    config.temporal_strength = 0;
    config.sharpness = 0;
    config.fps_counter = false;
    config.frame_prediction = false;
    config.frame_generator = FrameGeneratorMode::off;
    config.temperature_display = false;
    config.bubble_style = BubbleStyle::deep_lens;
    config.bubble_size_index = kBubbleSizeDefaultIndex;
    config.menu_theme = MenuTheme::minimal_white;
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

constexpr char kHeaderV8[] = "PNE_RENDER_CONFIG_V8\n";
constexpr char kHeaderV10[] = "PNE_RENDER_CONFIG_V10\n";
constexpr char kHeaderV9[] = "PNE_RENDER_CONFIG_V9\n";
constexpr char kHeaderV7[] = "PNE_RENDER_CONFIG_V7\n";
constexpr char kHeaderV6[] = "PNE_RENDER_CONFIG_V6\n";
constexpr char kHeaderV5[] = "PNE_RENDER_CONFIG_V5\n";
constexpr char kHeaderV4[] = "PNE_RENDER_CONFIG_V4\n";
constexpr char kHeaderV3[] = "PNE_RENDER_CONFIG_V3\n";
constexpr char kHeaderV2[] = "PNE_RENDER_CONFIG_V2\n";
constexpr char kHeaderV1[] = "PNE_RENDER_CONFIG_V1\n";

template <std::size_t N>
bool consume_header(const char*& p, std::size_t length,
                    const char (&header)[N]) noexcept {
    if (length < N - 1 || std::memcmp(p, header, N - 1) != 0) {
        return false;
    }
    p += N - 1;
    return true;
}

int serialized_field_count(int version) noexcept {
    switch (version) {
        case 10:
        case 9: return 22;
        case 8:
        case 7: return 21;
        case 6: return 20;
        case 5: return 19;
        case 4: return 18;
        case 3: return 15;
        case 2: return 10;
        default: return 2;  // V1
    }
}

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
    if (up) {
        return value >= kPercentMax - kPercentStep
                   ? kPercentMax
                   : static_cast<std::uint8_t>(value + kPercentStep);
    }
    return value <= low + kPercentStep
               ? low
               : static_cast<std::uint8_t>(value - kPercentStep);
}

// Fail closed: no neural work, plain flip.
void disable_neural(EffectiveRenderConfig* effective) noexcept {
    effective->adapter.schedule.budget = 0;
    effective->adapter.schedule.max_scale = SrScale::fallback;
    effective->max_scale = SrScale::fallback;
    effective->cost_factor = 0;
    effective->neural_relevance_weight = 0;
    effective->neural_blend_permille = 0;
    effective->base_blend_permille = 1000;
}

SrScale min_scale(SrScale a, SrScale b) noexcept {
    return static_cast<std::uint8_t>(a) < static_cast<std::uint8_t>(b) ? a
                                                                        : b;
}

}  // namespace

std::uint32_t fps_target_frame_time_us(FpsTarget target) noexcept {
    switch (target) {
        case FpsTarget::fps30: return kFrameTime30FpsUs;
        case FpsTarget::fps60: return kFrameTime60FpsUs;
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
               : kBubbleDiameterDefaultPermille * percent /
                     kPercentDenominator;
}

bool render_multiplier_valid(std::uint8_t multiplier) noexcept {
    return multiplier >= kRenderMultiplierMin &&
           multiplier <= kRenderMultiplierMax;
}

SrScale render_multiplier_max_scale(std::uint8_t multiplier) noexcept {
    if (!render_multiplier_valid(multiplier)) {
        return SrScale::fallback;
    }
    if (multiplier == 1) return SrScale::x1;
    if (multiplier == 2) return SrScale::x2;
    if (multiplier <= 4) return SrScale::x4;
    if (multiplier <= 8) return SrScale::x8;
    return SrScale::x16;
}

std::uint32_t render_multiplier_cost_factor(
    std::uint8_t multiplier) noexcept {
    if (!render_multiplier_valid(multiplier)) return 0;
    const std::uint32_t m = multiplier;
    return (m * m + 3) / 4;
}

std::uint32_t render_multiplier_relevance_weight(
    std::uint8_t multiplier) noexcept {
    return render_multiplier_valid(multiplier) ? multiplier : 0;
}

std::uint32_t render_multiplier_neural_blend_permille(
    std::uint8_t multiplier) noexcept {
    if (!render_multiplier_valid(multiplier)) return 0;
    const std::uint32_t m = multiplier;
    return (1000 * m + (m + 1) / 2) / (m + 1);
}

std::uint32_t render_multiplier_base_blend_permille(
    std::uint8_t multiplier) noexcept {
    if (!render_multiplier_valid(multiplier)) return 1000;
    return 1000 - render_multiplier_neural_blend_permille(multiplier);
}

std::uint8_t render_multiplier_blend_channel(
    std::uint8_t base, std::uint8_t neural,
    std::uint8_t multiplier) noexcept {
    if (!render_multiplier_valid(multiplier)) return base;
    const std::uint32_t m = multiplier;
    const std::uint32_t v =
        (base + m * neural + (m + 1) / 2) / (m + 1);
    return static_cast<std::uint8_t>(v > 255 ? 255 : v);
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
    config.menu_theme = MenuTheme::minimal_white;
    return config;
}

// Title id <-> title_key: 9 base-36 digits (4 letters +
// 5 digits) packed into the u64 key, offset by 2 so no id
// collides with 0 (unknown) or 1 (Default profile).
constexpr std::uint64_t kTitleKeyOffset = 2;
constexpr std::uint64_t kTitleKeyPackedMax = 101559956668416ull;  // 36^9

bool title_key_from_title_id(const char* title_id,
                             std::uint64_t* key_out) noexcept {
    if (key_out != nullptr) *key_out = 0;
    if (title_id == nullptr || key_out == nullptr) return false;
    std::uint64_t packed = 0;
    for (int i = 0; i < 9; ++i) {
        const char c = title_id[i];
        std::uint64_t digit;
        if (i < 4) {
            if (c < 'A' || c > 'Z') return false;
            digit = static_cast<std::uint64_t>(c - 'A' + 10);
        } else {
            if (c < '0' || c > '9') return false;
            digit = static_cast<std::uint64_t>(c - '0');
        }
        packed = packed * 36 + digit;
    }
    if (title_id[9] != '\0') return false;
    *key_out = packed + kTitleKeyOffset;
    return true;
}

bool title_id_from_title_key(std::uint64_t title_key,
                             char* out,
                             std::size_t capacity) noexcept {
    if (out != nullptr && capacity > 0) out[0] = '\0';
    if (out == nullptr || capacity < 10) return false;
    if (title_key < kTitleKeyOffset ||
        title_key - kTitleKeyOffset >= kTitleKeyPackedMax)
        return false;
    std::uint64_t packed = title_key - kTitleKeyOffset;
    char id[10];
    id[9] = '\0';
    for (int i = 8; i >= 0; --i) {
        const std::uint64_t digit = packed % 36;
        packed /= 36;
        id[i] = digit < 10
                    ? static_cast<char>('0' + digit)
                    : static_cast<char>('A' + digit - 10);
    }
    // Only the canonical 4-letters + 5-digits shape decodes;
    // other packed values are opaque legacy keys.
    std::uint64_t round_trip = 0;
    if (!title_key_from_title_id(id, &round_trip) ||
        round_trip != title_key)
        return false;
    std::memcpy(out, id, sizeof(id));
    return true;
}

bool title_render_config_valid(const TitleRenderConfig& c) noexcept {
    return c.title_key != 0 && render_multiplier_valid(c.multiplier) &&
           static_cast<std::uint8_t>(c.mode) <=
               static_cast<std::uint8_t>(RenderMode::quality) &&
           static_cast<std::uint8_t>(c.fps_target) <=
               static_cast<std::uint8_t>(FpsTarget::unlocked) &&
           percent_valid(c.temporal_strength) &&
           c.tile_budget_percent >= kTileBudgetMinPercent &&
           percent_valid(c.tile_budget_percent) &&
           percent_valid(c.sharpness) && percent_valid(c.veil_reduction) &&
           percent_valid(c.vibrance) && percent_valid(c.clarity) &&
           percent_valid(c.deep_blacks) &&
           c.color_temperature >= kColorTemperatureMin &&
           c.color_temperature <= kColorTemperatureMax &&
           static_cast<std::uint8_t>(c.frame_generator) <=
               static_cast<std::uint8_t>(FrameGeneratorMode::automatic) &&
           c.temperature_alert_c >= kTemperatureAlertMinC &&
           c.temperature_alert_c <= kTemperatureAlertMaxC &&
           static_cast<std::uint8_t>(c.bubble_style) <
               static_cast<std::uint8_t>(BubbleStyle::count) &&
           c.bubble_size_index < kBubbleSizeCount &&
           static_cast<std::uint8_t>(c.menu_theme) <
               static_cast<std::uint8_t>(MenuTheme::count);
}

TitleRenderConfig render_config_for_title(
    const RenderConfigStore* store, std::uint64_t title_key) noexcept {
    if (!store_sane(store) || title_key == 0) {
        return plain_for(title_key);
    }
    const std::size_t i = find_entry(store, title_key);
    if (i >= store->count) {
        // No saved per-game profile: inherit the saved
        // Default profile (tray app Default tab) retargeted
        // to this title; absent that, universal default. A
        // corrupt Default entry fails closed, never enables.
        if (title_key != kUniversalTitleKey) {
            const std::size_t d =
                find_entry(store, kUniversalTitleKey);
            if (d < store->count) {
                if (!title_render_config_valid(store->entries[d]))
                    return plain_for(title_key);
                TitleRenderConfig inherited = store->entries[d];
                inherited.title_key = title_key;
                return inherited;
            }
        }
        return universal_default_render_config(title_key);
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
    if (i >= store->count &&
        store->count >= kMaxTitleRenderConfigs) {
        return false;
    }
    // `changed` is against the profile in effect before the
    // save (saved entry, inherited Default, or universal),
    // so callers flush exactly when the effective config
    // moves -- e.g. a new per-game profile equal to the
    // universal default still changes a title that was
    // inheriting a customized Default.
    const TitleRenderConfig before =
        render_config_for_title(store, config.title_key);
    if (i < store->count) {
        store->entries[i] = config;
    } else {
        store->entries[store->count++] = config;
    }
    if (changed != nullptr) {
        *changed = !configs_equal(before, config);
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
    const TitleRenderConfig before =
        render_config_for_title(store, title_key);
    for (std::size_t k = i + 1; k < store->count; ++k) {
        store->entries[k - 1] = store->entries[k];
    }
    --store->count;
    store->entries[store->count] = TitleRenderConfig{};
    if (changed != nullptr) {
        // Against what the title inherits after removal
        // (Default profile or universal), not the universal
        // alone: resetting a 4x game onto a 6x Default is a
        // real change and must flush.
        *changed = !configs_equal(
            before, render_config_for_title(store, title_key));
    }
    return true;
}

std::size_t render_config_store_serialize(
    const RenderConfigStore* store, char* out,
    std::size_t capacity) noexcept {
    if (out != nullptr && capacity > 0) out[0] = '\0';
    if (!store_sane(store)) return 0;
    char scratch[sizeof(kHeaderV10) +
                 kMaxTitleRenderConfigs * kSerializedEntryScratchBytes];
    int n = std::snprintf(scratch, sizeof(scratch), "%s", kHeaderV10);
    if (n < 0) return 0;
    std::size_t used = static_cast<std::size_t>(n);
    for (std::size_t i = 0; i < store->count; ++i) {
        const TitleRenderConfig& e = store->entries[i];
        if (!title_render_config_valid(e)) return 0;
        n = std::snprintf(
            scratch + used, sizeof(scratch) - used,
            "%llu %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n",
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
            static_cast<unsigned>(e.color_temperature +
                                  kColorTemperatureSerializedOffset),
            e.fps_counter ? 1u : 0u, e.frame_prediction ? 1u : 0u,
            static_cast<unsigned>(e.frame_generator),
            e.temperature_display ? 1u : 0u,
            static_cast<unsigned>(e.temperature_alert_c),
            static_cast<unsigned>(e.bubble_style),
            static_cast<unsigned>(e.bubble_size_index),
            static_cast<unsigned>(e.menu_theme),
            e.effects_enabled ? 1u : 0u);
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
    // In-game saves before the n-1 fix wrote the serializer's
    // NUL terminator into the file (saved bytes=73, then
    // corrupt on load with the same fnv). Accept exactly
    // that one trailing NUL so those configs recover; any
    // other stray byte still fails closed below.
    if (length > 0 && text[length - 1] == '\0') --length;
    const char* p = text;
    const char* end = text + length;
    int version = 1;
    if (consume_header(p, length, kHeaderV10)) {
        version = 10;
    } else if (consume_header(p, length, kHeaderV9)) {
        version = 9;
    } else if (consume_header(p, length, kHeaderV8)) {
        version = 8;
    } else if (consume_header(p, length, kHeaderV7)) {
        version = 7;
    } else if (consume_header(p, length, kHeaderV6)) {
        version = 6;
    } else if (consume_header(p, length, kHeaderV5)) {
        version = 5;
    } else if (consume_header(p, length, kHeaderV4)) {
        version = 4;
    } else if (consume_header(p, length, kHeaderV3)) {
        version = 3;
    } else if (consume_header(p, length, kHeaderV2)) {
        version = 2;
    } else if (!consume_header(p, length, kHeaderV1)) {
        return false;
    }
    RenderConfigStore parsed;
    while (p < end) {
        std::uint64_t fields[kMaxSerializedFields] = {};
        const int field_count = serialized_field_count(version);
        for (int f = 0; f < field_count; ++f) {
            const char separator = f + 1 == field_count ? '\n' : ' ';
            if (!parse_field(p, end, separator, &fields[f])) return false;
        }
        TitleRenderConfig config =
            universal_default_render_config(fields[0]);
        config.multiplier = static_cast<std::uint8_t>(fields[1]);
        if (fields[1] > kRenderMultiplierMax) return false;
        if (version >= 2) {
            if (fields[2] > static_cast<std::uint64_t>(RenderMode::quality) ||
                fields[3] > static_cast<std::uint64_t>(FpsTarget::unlocked) ||
                fields[4] > kSerializedBoolMax || fields[5] > kPercentMax ||
                fields[6] > kPercentMax || fields[7] > kPercentMax ||
                (version == 2 && (fields[8] > kSerializedBoolMax ||
                                  fields[9] > kSerializedBoolMax))) {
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
                if (fields[8] > kPercentMax || fields[9] > kPercentMax ||
                    fields[10] > kPercentMax || fields[11] > kPercentMax ||
                    fields[12] > kColorTemperatureSerializedMax ||
                    fields[13] > kSerializedBoolMax ||
                    fields[14] > kSerializedBoolMax ||
                    (version >= 4 &&
                     (fields[15] > static_cast<std::uint64_t>(
                                       FrameGeneratorMode::automatic) ||
                      fields[16] > kSerializedBoolMax ||
                      fields[17] < kTemperatureAlertMinC ||
                      fields[17] > kTemperatureAlertMaxC ||
                      (version >= 5 &&
                       (fields[18] >= static_cast<std::uint64_t>(
                            BubbleStyle::count) ||
                        (version >= 6 &&
                         fields[19] >= kBubbleSizeCount) ||
                        (version >= 7 &&
                         fields[20] >= static_cast<std::uint64_t>(
                             MenuTheme::count)) ||
                        (version >= 9 &&
                         fields[21] > kSerializedBoolMax)))))) {
                    return false;
                }
                config.veil_reduction = static_cast<std::uint8_t>(fields[8]);
                config.vibrance = static_cast<std::uint8_t>(fields[9]);
                config.clarity = static_cast<std::uint8_t>(fields[10]);
                config.deep_blacks =
                    static_cast<std::uint8_t>(fields[11]);
                config.color_temperature = static_cast<std::int8_t>(
                    static_cast<int>(fields[12]) -
                    kColorTemperatureSerializedOffset);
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
                if (version >= 6) {
                    config.bubble_size_index =
                        static_cast<std::uint8_t>(fields[19]);
                }
                if (version >= 8) {
                    config.menu_theme =
                        static_cast<MenuTheme>(fields[20]);
                }
                if (version >= 9)
                    config.effects_enabled = fields[21] != 0;
                // One-time theme migration (Deniz 2026-12-13):
                // a theme saved by <=0.22 (Carbon Pro default
                // era) must not hide the Minimal White default
                // he chose. Other settings are preserved;
                // themes stay switchable, and V10 saves keep
                // whatever he picks next.
                if (version < 10)
                    config.menu_theme = MenuTheme::minimal_white;
                // Before V9 effects default ON (universal).
                // Older versions: absent fields take the
                // universal default already in `config`
                // (deep lens before V5, default size
                // before V6, Minimal White theme).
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

bool render_menu_row_value_text(const TitleRenderConfig& config,
                                RenderMenuRow row, char* out,
                                std::size_t capacity) noexcept {
    if (out == nullptr || capacity == 0) return false;
    out[0] = '\0';
    const char* text = nullptr;
    char scratch[24];
    auto percent = [&](std::uint8_t value,
                       std::uint8_t max = kPercentMax) {
        if (value > max) {
            text = "Invalid";
            return;
        }
        std::snprintf(scratch, sizeof(scratch), "%u%%",
                      static_cast<unsigned>(value));
        text = scratch;
    };
    auto on_off = [&](bool value) { text = value ? "On" : "Off"; };
    switch (row) {
        case RenderMenuRow::effects:
            on_off(config.effects_enabled);
            break;
        case RenderMenuRow::multiplier:
            if (!render_multiplier_valid(config.multiplier)) {
                text = "Invalid";
                break;
            }
            std::snprintf(scratch, sizeof(scratch), "%ux",
                          static_cast<unsigned>(config.multiplier));
            text = scratch;
            break;
        case RenderMenuRow::mode:
            text = config.mode == RenderMode::performance ? "Perf"
                   : config.mode == RenderMode::balanced ? "Balanced"
                   : config.mode == RenderMode::quality ? "Quality"
                                                         : "Invalid";
            break;
        case RenderMenuRow::fps_target:
            text = config.fps_target == FpsTarget::fps30 ? "30"
                   : config.fps_target == FpsTarget::fps60 ? "60"
                   : config.fps_target == FpsTarget::unlocked
                       ? "Unlocked"
                       : "Invalid";
            break;
        case RenderMenuRow::dynamic_resolution:
            on_off(config.dynamic_resolution);
            break;
        case RenderMenuRow::temporal_strength:
            percent(config.temporal_strength);
            break;
        case RenderMenuRow::tile_budget:
            percent(config.tile_budget_percent);
            break;
        case RenderMenuRow::sharpness:
            percent(config.sharpness);
            break;
        case RenderMenuRow::veil_reduction:
            percent(config.veil_reduction);
            break;
        case RenderMenuRow::vibrance:
            percent(config.vibrance);
            break;
        case RenderMenuRow::clarity:
            percent(config.clarity);
            break;
        case RenderMenuRow::deep_blacks:
            percent(config.deep_blacks);
            break;
        case RenderMenuRow::color_temperature:
            if (config.color_temperature < kColorTemperatureMin ||
                config.color_temperature > kColorTemperatureMax) {
                text = "Invalid";
                break;
            }
            std::snprintf(scratch, sizeof(scratch), "%+d",
                          static_cast<int>(config.color_temperature));
            text = scratch;
            break;
        case RenderMenuRow::image_enhance_preset:
            text = "Apply";
            break;
        case RenderMenuRow::fps_counter:
            on_off(config.fps_counter);
            break;
        case RenderMenuRow::frame_prediction:
            on_off(config.frame_prediction);
            break;
        case RenderMenuRow::frame_generator:
            text = config.frame_generator ==
                           FrameGeneratorMode::off
                       ? "Off"
                   : config.frame_generator ==
                           FrameGeneratorMode::x2
                       ? "2x"
                   : config.frame_generator ==
                           FrameGeneratorMode::automatic
                       ? "Auto"
                       : "Invalid";
            break;
        case RenderMenuRow::temperature_display:
            on_off(config.temperature_display);
            break;
        case RenderMenuRow::temperature_alert:
            if (config.temperature_alert_c < kTemperatureAlertMinC ||
                config.temperature_alert_c > kTemperatureAlertMaxC) {
                text = "Invalid";
                break;
            }
            std::snprintf(scratch, sizeof(scratch), "%uC",
                          static_cast<unsigned>(
                              config.temperature_alert_c));
            text = scratch;
            break;
        case RenderMenuRow::bubble_style: {
            static const char* const kStyleNames[] = {
                "Deep Lens", "Inclined", "Neon Cyan", "Sunset",
                "Frosted",   "Double Ring", "Green Dash",
                "Purple Pink", "Light Amber", "Strong Frame",
                "Simple"};
            static_assert(sizeof(kStyleNames) /
                                  sizeof(kStyleNames[0]) ==
                              static_cast<std::size_t>(
                                  BubbleStyle::count),
                          "one name per bubble style");
            const auto style =
                static_cast<std::size_t>(config.bubble_style);
            text = style < sizeof(kStyleNames) /
                               sizeof(kStyleNames[0])
                       ? kStyleNames[style]
                       : "Invalid";
            break;
        }
        case RenderMenuRow::bubble_size: {
            const std::uint8_t percent_value =
                bubble_size_percent(config.bubble_size_index);
            if (percent_value == 0) {
                text = "Invalid";
            } else {
                // Bubble size runs to 200%, past kPercentMax.
                percent(percent_value, 200);
            }
            break;
        }
        case RenderMenuRow::themes: {
            // Deniz's exact theme order: Apple Glass,
            // PS5 Clean, Neon
            // Jelly, Carbon Pro, Aurora, Minimal White,
            // Cyber HUD, Sunset, Deep Lens, GoldHEN Dark.
            static const char* const kThemeNames[] = {
                "Apple Glass", "PS5 Clean",   "Neon Jelly",
                "Carbon Pro",  "Aurora",      "Minimal White",
                "Cyber HUD",   "Sunset",      "Deep Lens",
                "GoldHEN Dark"};
            static_assert(sizeof(kThemeNames) /
                                  sizeof(kThemeNames[0]) ==
                              static_cast<std::size_t>(
                                  MenuTheme::count),
                          "one name per menu theme");
            const auto theme =
                static_cast<std::size_t>(config.menu_theme);
            text = theme < sizeof(kThemeNames) /
                               sizeof(kThemeNames[0])
                       ? kThemeNames[theme]
                       : "Invalid";
            break;
        }
        case RenderMenuRow::reset_default:
            text = "Default";
            break;
        case RenderMenuRow::close:
            text = "Exit";
            break;
        case RenderMenuRow::count:
            text = "Invalid";
            break;
    }
    if (text == nullptr) return false;
    const std::size_t length = std::strlen(text);
    if (length + 1 > capacity) return false;
    std::memcpy(out, text, length + 1);
    return true;
}

namespace {

// Tray-app tab helpers. Loading a profile always discards
// unsaved pending edits (pending == saved on entry).
void menu_load_profile(RenderMenuState* state,
                       const RenderConfigStore* store,
                       std::uint64_t title_key) noexcept {
    state->title_key = title_key;
    state->pending = render_config_for_title(store, title_key);
    state->saved = state->pending;
    state->row = RenderMenuRow::effects;
    state->themes_open = false;
    state->theme_cursor =
        static_cast<std::uint8_t>(state->pending.menu_theme);
}

void menu_refresh_per_game_list(
    RenderMenuState* state,
    const RenderConfigStore* store) noexcept {
    state->per_game_count = 0;
    for (std::size_t i = 0; i < store->count; ++i) {
        const std::uint64_t key = store->entries[i].title_key;
        if (key == kUniversalTitleKey || key == 0) continue;
        state->per_game_keys[state->per_game_count++] = key;
    }
    // Cursor may sit on "+ NEW GAME" (== count); clamp only
    // past it (e.g. after a reset removed the last profile).
    if (state->per_game_cursor > state->per_game_count)
        state->per_game_cursor = state->per_game_count;
}

void menu_show_tab(RenderMenuState* state,
                   const RenderConfigStore* store,
                   RenderMenuTab tab) noexcept {
    state->tab = tab;
    state->title_editor_open = false;
    if (tab == RenderMenuTab::per_game) {
        menu_refresh_per_game_list(state, store);
        state->per_game_list_open = true;
        // Keep pending/saved on the Default profile behind
        // the list so the panel theme stays the app's.
        menu_load_profile(state, store, kUniversalTitleKey);
    } else {
        state->per_game_list_open = false;
        menu_load_profile(state, store, kUniversalTitleKey);
    }
}

bool per_game_keys_sane(const RenderMenuState& state) noexcept {
    for (std::uint8_t i = 0; i < state.per_game_count; ++i) {
        const std::uint64_t key = state.per_game_keys[i];
        if (key == 0 || key == kUniversalTitleKey) return false;
        for (std::uint8_t k = static_cast<std::uint8_t>(i + 1);
             k < state.per_game_count; ++k) {
            if (state.per_game_keys[k] == key) return false;
        }
    }
    return true;
}

bool title_editor_valid(const RenderMenuState& state) noexcept {
    std::uint64_t key = 0;
    return state.title_editor_cursor < 9 &&
           title_key_from_title_id(state.title_editor, &key);
}

}  // namespace

bool render_menu_open(RenderMenuState* state,
                      const RenderConfigStore* store,
                      std::uint64_t title_key) noexcept {
    if (state == nullptr) return false;
    *state = RenderMenuState{};
    if (!store_sane(store) || title_key == 0) return false;
    state->open = true;
    state->title_key = title_key;
    state->row = RenderMenuRow::effects;
    state->pending = render_config_for_title(store, title_key);
    state->saved = state->pending;
    state->themes_open = false;
    state->theme_cursor =
        static_cast<std::uint8_t>(state->pending.menu_theme);
    return true;
}

bool render_menu_open_tabs(RenderMenuState* state,
                           const RenderConfigStore* store) noexcept {
    if (!render_menu_open(state, store, kUniversalTitleKey))
        return false;
    state->tabs_enabled = true;
    state->tab = RenderMenuTab::default_profile;
    menu_refresh_per_game_list(state, store);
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
            static_cast<std::uint8_t>(RenderMenuRow::count) ||
        state->theme_cursor >=
            static_cast<std::uint8_t>(MenuTheme::count) ||
        static_cast<std::uint8_t>(state->tab) >
            static_cast<std::uint8_t>(RenderMenuTab::per_game) ||
        state->per_game_count > kMaxTitleRenderConfigs ||
        state->per_game_cursor > state->per_game_count ||
        (state->title_editor_open && !title_editor_valid(*state)) ||
        (state->per_game_list_open &&
         (!state->tabs_enabled ||
          state->tab != RenderMenuTab::per_game)) ||
        (state->title_editor_open &&
         (!state->tabs_enabled ||
          state->tab != RenderMenuTab::per_game ||
          state->per_game_list_open)) ||
        (state->themes_open &&
         (state->per_game_list_open ||
          state->title_editor_open)) ||
        (!state->tabs_enabled &&
         state->tab != RenderMenuTab::default_profile) ||
        !per_game_keys_sane(*state)) {
        *state = RenderMenuState{};
        RenderMenuVerdict verdict = verdict_for(*state);
        verdict.plain_flip = true;
        verdict.flush_temporal_cache = true;
        return verdict;
    }

    RenderMenuVerdict extra;
    TitleRenderConfig& pending = state->pending;
    if (state->themes_open) {
        // Themes submenu: move = live preview in pending,
        // confirm = save theme + back to main menu, back =
        // discard preview. Other pending edits are untouched.
        constexpr auto kThemes =
            static_cast<std::uint8_t>(MenuTheme::count);
        switch (action) {
            case RenderMenuAction::none:
            case RenderMenuAction::tab_prev:
            case RenderMenuAction::tab_next:
                break;  // no tab switch mid-theme-preview
            case RenderMenuAction::down:
            case RenderMenuAction::right:
                state->theme_cursor = static_cast<std::uint8_t>(
                    (state->theme_cursor + 1) % kThemes);
                pending.menu_theme =
                    static_cast<MenuTheme>(state->theme_cursor);
                break;
            case RenderMenuAction::up:
            case RenderMenuAction::left:
                state->theme_cursor = static_cast<std::uint8_t>(
                    (state->theme_cursor + kThemes - 1) % kThemes);
                pending.menu_theme =
                    static_cast<MenuTheme>(state->theme_cursor);
                break;
            case RenderMenuAction::confirm: {
                pending.menu_theme =
                    static_cast<MenuTheme>(state->theme_cursor);
                // Cosmetic change: flush only when a render
                // setting also moved since the last save.
                TitleRenderConfig before = state->saved;
                TitleRenderConfig after = pending;
                before.menu_theme = after.menu_theme;
                bool changed = false;
                if (render_config_set(store, pending, &changed)) {
                    extra.saved = true;
                    extra.flush_temporal_cache =
                        !configs_equal(before, after);
                    state->saved = pending;
                    state->themes_open = false;
                }
                break;
            }
            case RenderMenuAction::back:
                pending.menu_theme = state->saved.menu_theme;
                state->theme_cursor = static_cast<std::uint8_t>(
                    state->saved.menu_theme);
                state->themes_open = false;
                break;
        }
        RenderMenuVerdict result = verdict_for(*state);
        result.saved = extra.saved;
        result.flush_temporal_cache = extra.flush_temporal_cache;
        return result;
    }
    if (state->tabs_enabled && state->title_editor_open) {
        // Title-id editor: left/right pick the slot, up/down
        // cycle it (letters in slots 0-3, digits in 4-8),
        // confirm creates (seeded from Default, persisted
        // now) or opens the existing profile for that id.
        const std::uint8_t slot = state->title_editor_cursor;
        switch (action) {
            case RenderMenuAction::left:
                state->title_editor_cursor =
                    static_cast<std::uint8_t>((slot + 8) % 9);
                break;
            case RenderMenuAction::right:
                state->title_editor_cursor =
                    static_cast<std::uint8_t>((slot + 1) % 9);
                break;
            case RenderMenuAction::up:
            case RenderMenuAction::down: {
                const bool up = action == RenderMenuAction::up;
                char& c = state->title_editor[slot];
                if (slot < 4) {
                    c = static_cast<char>(
                        'A' + (c - 'A' + (up ? 1 : 25)) % 26);
                } else {
                    c = static_cast<char>(
                        '0' + (c - '0' + (up ? 1 : 9)) % 10);
                }
                break;
            }
            case RenderMenuAction::confirm: {
                std::uint64_t key = 0;
                if (title_key_from_title_id(state->title_editor,
                                            &key)) {
                    TitleRenderConfig profile =
                        render_config_for_title(store, key);
                    bool changed = false;
                    // Persist at creation so the profile is
                    // in the list (and on disk) even if the
                    // user backs out without tweaking a row.
                    // Full store: stay in the editor.
                    if (render_config_set(store, profile,
                                          &changed)) {
                        extra.saved = true;
                        extra.flush_temporal_cache = changed;
                        state->title_editor_open = false;
                        state->per_game_list_open = false;
                        menu_load_profile(state, store, key);
                        menu_refresh_per_game_list(state, store);
                    }
                }
                break;
            }
            case RenderMenuAction::back:
                state->title_editor_open = false;
                state->per_game_list_open = true;
                menu_refresh_per_game_list(state, store);
                break;
            case RenderMenuAction::none:
            case RenderMenuAction::tab_prev:
            case RenderMenuAction::tab_next:
                break;
        }
        RenderMenuVerdict result = verdict_for(*state);
        result.saved = extra.saved;
        result.flush_temporal_cache = extra.flush_temporal_cache;
        return result;
    }
    if (state->tabs_enabled && state->per_game_list_open) {
        const std::uint8_t items =
            static_cast<std::uint8_t>(state->per_game_count + 1);
        switch (action) {
            case RenderMenuAction::up:
                state->per_game_cursor = static_cast<std::uint8_t>(
                    (state->per_game_cursor + items - 1) % items);
                break;
            case RenderMenuAction::down:
                state->per_game_cursor = static_cast<std::uint8_t>(
                    (state->per_game_cursor + 1) % items);
                break;
            case RenderMenuAction::confirm:
                if (state->per_game_cursor <
                    state->per_game_count) {
                    const std::uint64_t key = state->per_game_keys
                        [state->per_game_cursor];
                    state->per_game_list_open = false;
                    menu_load_profile(state, store, key);
                } else {
                    state->per_game_list_open = false;
                    state->title_editor_open = true;
                    std::memcpy(state->title_editor, "CUSA00000",
                                10);
                    state->title_editor_cursor = 0;
                }
                break;
            case RenderMenuAction::back:
            case RenderMenuAction::tab_prev:
                menu_show_tab(state, store,
                              RenderMenuTab::default_profile);
                break;
            case RenderMenuAction::tab_next:
                break;  // already on the last tab
            case RenderMenuAction::none:
            case RenderMenuAction::left:
            case RenderMenuAction::right:
                break;
        }
        RenderMenuVerdict result = verdict_for(*state);
        result.saved = extra.saved;
        result.flush_temporal_cache = extra.flush_temporal_cache;
        return result;
    }
    if (state->tabs_enabled &&
        (action == RenderMenuAction::tab_prev ||
         action == RenderMenuAction::tab_next)) {
        // L1/R1 from either config view; unsaved edits are
        // discarded, saved profiles are already in the store.
        if (action == RenderMenuAction::tab_next &&
            state->tab == RenderMenuTab::default_profile)
            menu_show_tab(state, store, RenderMenuTab::per_game);
        else if (action == RenderMenuAction::tab_prev &&
                 state->tab == RenderMenuTab::per_game)
            menu_show_tab(state, store,
                          RenderMenuTab::default_profile);
        RenderMenuVerdict result = verdict_for(*state);
        result.saved = extra.saved;
        result.flush_temporal_cache = extra.flush_temporal_cache;
        return result;
    }
    const bool right = action == RenderMenuAction::right;
    const bool left = action == RenderMenuAction::left;
    switch (action) {
        case RenderMenuAction::none:
        case RenderMenuAction::tab_prev:
        case RenderMenuAction::tab_next:
            break;  // in-game menu has no tabs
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
                case RenderMenuRow::mode:
                    pending.mode = cycle_enum(
                        pending.mode, right,
                        static_cast<int>(RenderMode::quality) + 1);
                    break;
                case RenderMenuRow::fps_target:
                    pending.fps_target = cycle_enum(
                        pending.fps_target, right,
                        static_cast<int>(FpsTarget::unlocked) + 1);
                    break;
                case RenderMenuRow::dynamic_resolution:
                    pending.dynamic_resolution = !pending.dynamic_resolution;
                    break;
                case RenderMenuRow::temporal_strength:
                    pending.temporal_strength =
                        step_percent(pending.temporal_strength, right, 0);
                    break;
                case RenderMenuRow::tile_budget:
                    pending.tile_budget_percent =
                        step_percent(pending.tile_budget_percent, right,
                                     kTileBudgetMinPercent);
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
                        clamp_int(pending.color_temperature +
                                      (right ? kColorTemperatureStep
                                             : -kColorTemperatureStep),
                                  kColorTemperatureMin,
                                  kColorTemperatureMax));
                    break;
                case RenderMenuRow::image_enhance_preset:
                    break;  // confirm applies the preset
                case RenderMenuRow::effects:
                    pending.effects_enabled =
                        !pending.effects_enabled;
                    break;
                case RenderMenuRow::fps_counter:
                    pending.fps_counter = !pending.fps_counter;
                    break;
                case RenderMenuRow::frame_prediction:
                    pending.frame_prediction = !pending.frame_prediction;
                    break;
                case RenderMenuRow::frame_generator:
                    pending.frame_generator = cycle_enum(
                        pending.frame_generator, right,
                        static_cast<int>(FrameGeneratorMode::automatic) + 1);
                    break;
                case RenderMenuRow::temperature_display:
                    pending.temperature_display =
                        !pending.temperature_display;
                    break;
                case RenderMenuRow::temperature_alert:
                    pending.temperature_alert_c = static_cast<std::uint8_t>(
                        clamp_int(pending.temperature_alert_c +
                                      (right ? kTemperatureAlertStepC
                                             : -kTemperatureAlertStepC),
                                  kTemperatureAlertMinC,
                                  kTemperatureAlertMaxC));
                    break;
                case RenderMenuRow::bubble_style:
                    pending.bubble_style = cycle_enum(
                        pending.bubble_style, right,
                        static_cast<int>(BubbleStyle::count));
                    break;
                case RenderMenuRow::bubble_size:
                    pending.bubble_size_index =
                        static_cast<std::uint8_t>(
                            (pending.bubble_size_index +
                             (right ? 1 : kBubbleSizeCount - 1)) %
                            kBubbleSizeCount);
                    break;
                case RenderMenuRow::themes:
                    break;  // confirm opens the Themes submenu
                case RenderMenuRow::reset_default:
                case RenderMenuRow::close:
                case RenderMenuRow::count:
                    break;
            }
            break;
        case RenderMenuAction::confirm:
            if (state->row == RenderMenuRow::themes) {
                state->themes_open = true;
                state->theme_cursor = static_cast<std::uint8_t>(
                    pending.menu_theme);
                break;
            }
            if (state->row == RenderMenuRow::close) {
                if (state->tabs_enabled &&
                    state->tab == RenderMenuTab::per_game) {
                    // CLOSE inside a per-game profile returns
                    // to the game list, not out of the app.
                    menu_show_tab(state, store,
                                  RenderMenuTab::per_game);
                    break;
                }
                state->pending = state->saved;
                state->open = false;
                break;
            }
            if (state->row == RenderMenuRow::reset_default) {
                // Reset removes the saved entry (back to the
                // universal default) instead of persisting an
                // explicit copy of the default profile.
                bool changed = false;
                if (render_config_reset(store, state->title_key,
                                        &changed)) {
                    extra.saved = true;
                    extra.flush_temporal_cache = changed;
                    // Back to what the title now inherits:
                    // the Default profile (per-game) or the
                    // universal default (Default tab itself).
                    state->pending = render_config_for_title(
                        store, state->title_key);
                    state->saved = state->pending;
                    state->theme_cursor = static_cast<std::uint8_t>(
                        state->pending.menu_theme);
                }
                break;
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
            if (state->tabs_enabled &&
                state->tab == RenderMenuTab::per_game) {
                // Back from a per-game profile: game list.
                menu_show_tab(state, store,
                              RenderMenuTab::per_game);
                break;
            }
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
    // Preset strengths (percent); temperature stays neutral.
    config->veil_reduction = 25;
    config->vibrance = 35;
    config->clarity = 40;
    config->deep_blacks = 25;
    config->color_temperature = 0;
}

ImageEnhanceSettings image_enhance_settings(
    const TitleRenderConfig& config) noexcept {
    ImageEnhanceSettings settings;
    if (!title_render_config_valid(config) ||
        !config.effects_enabled) {
        return settings;
    }
    settings.veil_reduction = config.veil_reduction;
    settings.vibrance = config.vibrance;
    settings.clarity = config.clarity;
    settings.deep_blacks = config.deep_blacks;
    settings.color_temperature = config.color_temperature;
    settings.enabled = config.veil_reduction > 0 || config.vibrance > 0 ||
                       config.clarity > 0 || config.deep_blacks > 0 ||
                       config.color_temperature != 0;
    // +0.6 saturation at full vibrance, with skin/HUD protection.
    settings.saturation_gain =
        1.0f + 0.6f * static_cast<float>(config.vibrance) /
                   static_cast<float>(kPercentDenominator);
    if (config.vibrance > 0) {
        settings.skin_protection = 0.7f;
        settings.hud_protection = 0.8f;
    }
    // 20 K of white-balance shift per temperature point.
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
                target == 0 ||
                frame_time_us <= target * 85 / kPercentDenominator;
            if (comfortable &&
                state->current_multiplier < config.multiplier) {
                // Step up only after 60 comfortable frames in a row.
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
            static_cast<std::int32_t>(config.temperature_alert_c) *
                kTenthsPerDegree;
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
        // EMA with weight 7/8 on history.
        state->ema_frame_time_us =
            (state->ema_frame_time_us * 7 + frame_time_us) / 8;
    }
    ++state->frames;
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
    effective.neural_relevance_weight =
        render_multiplier_relevance_weight(effective.multiplier);
    effective.neural_blend_permille =
        render_multiplier_neural_blend_permille(effective.multiplier);
    effective.base_blend_permille =
        render_multiplier_base_blend_permille(effective.multiplier);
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
            static_cast<std::int32_t>(title.temperature_alert_c) *
            kTenthsPerDegree;
    }

    // 1x already applies neural (relevance 1:1, native
    // scale); only toggle/menu/config/effects gate it.
    const bool allowed = config_ok && title.effects_enabled &&
                         toggle.enabled && !menu_open &&
                         render_multiplier_valid(effective_multiplier) &&
                         effective_multiplier <= title.multiplier;
    if (!allowed) {
        disable_neural(&effective);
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
        title.tile_budget_percent / kPercentDenominator *
        mode_budget_percent / kPercentDenominator;
    // Sharpness (+0.5%/point) and image-enhance pass costs.
    const ImageEnhanceSettings enhance = image_enhance_settings(title);
    const std::uint64_t scaled_cost =
        static_cast<std::uint64_t>(base.cost_per_budget_unit_us) *
        effective.cost_factor *
        (kPercentDenominator + title.sharpness / 2 + enhance.cost_percent) /
        kPercentDenominator;
    if (budget == 0 || reserve > std::numeric_limits<std::uint32_t>::max() ||
        scaled_cost > std::numeric_limits<std::uint32_t>::max() ||
        scaled_cost == 0) {
        disable_neural(&effective);
        return effective;
    }
    effective.adapter.schedule.budget = static_cast<std::uint32_t>(budget);
    effective.adapter.schedule.min_importance = min_importance;
    effective.adapter.deadline_reserve_us =
        static_cast<std::uint32_t>(reserve);
    effective.adapter.cost_per_budget_unit_us =
        static_cast<std::uint32_t>(scaled_cost);
    // Temporal strength maps to a cache age of up to 16 frames.
    effective.adapter.max_cache_age_frames =
        static_cast<std::uint64_t>(title.temporal_strength) * 16 /
        kPercentDenominator;
    effective.adapter.target_frame_time_us =
        effective.target_frame_time_us != 0
            ? effective.target_frame_time_us
            : base.target_frame_time_us;

    const SrScale cap = min_scale(
        min_scale(effective.max_scale, mode_cap), base.schedule.max_scale);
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
        !title.effects_enabled ||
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
