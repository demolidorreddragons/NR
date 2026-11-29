/**
 * @file telemetry_bridge.h
 * @brief Telemetry bridge for GoldHEN plugin
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Telemetry API
// ============================================================================

/**
 * Start telemetry capture.
 * @param root Root directory for capture files
 * @return 0 on success
 */
int pne_telemetry_start(const char* root);

/**
 * Stop telemetry capture.
 */
void pne_telemetry_stop(void);

/**
 * Called on each frame present.
 * @param ticks GPU timestamp
 * @param freq Timestamp frequency
 * @param title_id Game title ID
 * @param display_buffer Display buffer index
 * @return 0 on success
 */
int pne_telemetry_on_present(uint64_t ticks, uint64_t freq, uint32_t title_id, uint32_t display_buffer);

/**
 * Submit readback data from adapter.
 * @param rgba RGBA pixel data
 * @param w Width
 * @param h Height
 * @param pitch Row pitch in bytes
 * @param frame Frame index
 * @return 0 on success
 */
int pne_adapter_submit_readback(const void* rgba, uint32_t w, uint32_t h, uint32_t pitch, uint32_t frame);

#ifdef __cplusplus
}
#endif