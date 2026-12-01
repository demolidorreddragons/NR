/**
 * @file telemetry_bridge.cpp
 * @brief Telemetry Bridge Implementation
 *
 * Bridges telemetry system to GoldHEN plugin exports.
 */

#include "telemetry_bridge.h"
#include "telemetry.hpp"
#include <kernel.h>

extern "C" int pne_telemetry_start(const char* root) {
    return ::pne_telemetry_start(root) ? 0 : -1;
}

extern "C" void pne_telemetry_stop(void) {
    ::pne_telemetry_stop();
}

extern "C" int pne_telemetry_on_present(uint64_t ticks, uint64_t freq, uint32_t title_id, uint32_t display_buffer) {
    return ::pne_telemetry_on_present(ticks, freq, title_id, display_buffer) ? 0 : -1;
}

extern "C" int pne_adapter_submit_readback(const void* rgba, uint32_t w, uint32_t h, uint32_t pitch, uint32_t frame) {
    // Store readback data for telemetry
    uint32_t data[8] = { w, h, pitch, frame, 0, 0, 0, 0 };
    ::pne_telemetry_record_event(PNE_TELEMETRY_EVENT_CAPTURE_END, frame, data);
    return 0;
}