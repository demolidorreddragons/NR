cmake_minimum_required(VERSION 3.16)
project(ps4_neural_engine_telemetry LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Threads REQUIRED)

# Define PNE_HOST_TEST for host-side testing (disables PS4-specific headers)
# Force ON when building in GitHub Actions (CI environment)
if(DEFINED ENV{GITHUB_ACTIONS})
    set(PNE_HOST_TEST ON CACHE BOOL "Enable host-side testing with mock PS4 types" FORCE)
    message(STATUS "CI detected - forcing PNE_HOST_TEST=ON")
else()
    option(PNE_HOST_TEST "Enable host-side testing with mock PS4 types" OFF)
endif()
message(STATUS "PNE_HOST_TEST = ${PNE_HOST_TEST}")
if(PNE_HOST_TEST)
    add_compile_definitions(PNE_HOST_TEST)
endif()

add_library(pne_telemetry
    src/telemetry.cpp
    src/telemetry_bridge.cpp
)
target_include_directories(pne_telemetry PUBLIC include)
target_link_libraries(pne_telemetry PUBLIC Threads::Threads)
add_executable(test_telemetry tests/test_telemetry.cpp)
target_link_libraries(test_telemetry PRIVATE pne_telemetry)
enable_testing()
add_test(NAME telemetry_writer COMMAND test_telemetry)

add_executable(test_telemetry_bridge tests/test_telemetry_bridge.cpp)
target_link_libraries(test_telemetry_bridge PRIVATE pne_telemetry)
add_test(NAME telemetry_bridge COMMAND test_telemetry_bridge)

# GCN8 resource table contract (host-side validation)
add_executable(test_gcn8_resource_table tests/test_gcn8_resource_table.cpp platform/ps4/gcn8/host/resource_table_contract.cpp)
target_include_directories(test_gcn8_resource_table PRIVATE include platform/ps4/gcn8/host)
add_test(NAME gcn8_resource_table COMMAND test_gcn8_resource_table)

# Adaptive SR tile scheduler (host-side contract, docs/ADAPTIVE_SUPER_RESOLUTION.md)
add_executable(test_adaptive_sr_scheduler tests/test_adaptive_sr_scheduler.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp)
target_include_directories(test_adaptive_sr_scheduler PRIVATE platform/ps4/gcn8/host)
add_test(NAME adaptive_sr_scheduler COMMAND test_adaptive_sr_scheduler)

# Adaptive SR draw-metadata importance heuristic (host-side contract)
add_executable(test_adaptive_sr_draw_importance tests/test_adaptive_sr_draw_importance.cpp platform/ps4/gcn8/host/adaptive_sr_draw_importance.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp)
target_include_directories(test_adaptive_sr_draw_importance PRIVATE platform/ps4/gcn8/host)
add_test(NAME adaptive_sr_draw_importance COMMAND test_adaptive_sr_draw_importance)

# Adaptive SR frame prediction / correction (host-side contract)
add_executable(test_adaptive_sr_prediction tests/test_adaptive_sr_prediction.cpp platform/ps4/gcn8/host/adaptive_sr_prediction.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp)
target_include_directories(test_adaptive_sr_prediction PRIVATE platform/ps4/gcn8/host)
add_test(NAME adaptive_sr_prediction COMMAND test_adaptive_sr_prediction)

# Adaptive SR command-buffer parser contract (host-side, decoder plug-in)
add_executable(test_adaptive_sr_cmdbuf tests/test_adaptive_sr_cmdbuf.cpp platform/ps4/gcn8/host/adaptive_sr_cmdbuf.cpp platform/ps4/gcn8/host/adaptive_sr_draw_importance.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp)
target_include_directories(test_adaptive_sr_cmdbuf PRIVATE platform/ps4/gcn8/host)
add_test(NAME adaptive_sr_cmdbuf COMMAND test_adaptive_sr_cmdbuf)

# GCN8 stage sequencing contract (13 stage kernels, barriers, planes)
add_executable(test_gcn8_stage_sequence tests/test_gcn8_stage_sequence.cpp platform/ps4/gcn8/host/stage_sequence.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp)
target_include_directories(test_gcn8_stage_sequence PRIVATE platform/ps4/gcn8/host)
add_test(NAME gcn8_stage_sequence COMMAND test_gcn8_stage_sequence)

# GoldHEN plugin runtime contract (read-only preflight, fail-closed gate)
add_executable(test_plugin_runtime_contract tests/test_plugin_runtime_contract.cpp platform/ps4/gcn8/host/plugin_runtime_contract.cpp platform/ps4/gcn8/host/stage_sequence.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp)
target_include_directories(test_plugin_runtime_contract PRIVATE platform/ps4/gcn8/host)
add_test(NAME plugin_runtime_contract COMMAND test_plugin_runtime_contract)

# Framebuffer adapter + temporal reconstruction contract (Fase 3, host-side)
add_executable(test_framebuffer_adapter tests/test_framebuffer_adapter.cpp platform/ps4/gcn8/host/framebuffer_adapter.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp)
target_include_directories(test_framebuffer_adapter PRIVATE platform/ps4/gcn8/host)
add_test(NAME framebuffer_adapter COMMAND test_framebuffer_adapter)

# First-title adapter profile (God of War Ragnarok; host-side,
# device-observed evidence only, observe-only until qualified)
add_executable(test_title_adapter_profile tests/test_title_adapter_profile.cpp platform/ps4/gcn8/host/title_adapter_profile.cpp)
target_include_directories(test_title_adapter_profile PRIVATE platform/ps4/gcn8/host)
add_test(NAME title_adapter_profile COMMAND test_title_adapter_profile)

# Neural rendering controller toggle (host-side contract; OFF at
# boot, hold-to-enable, immediate OFF + temporal-cache flush)
add_executable(test_neural_toggle tests/test_neural_toggle.cpp platform/ps4/gcn8/host/neural_toggle.cpp platform/ps4/gcn8/host/framebuffer_adapter.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp)
target_include_directories(test_neural_toggle PRIVATE platform/ps4/gcn8/host)
add_test(NAME neural_toggle COMMAND test_neural_toggle)

# Per-title render config menu (multiplier/mode/FPS/dynamic/
# temporal/budget/sharpness/cleanup/counter/prediction, host)
add_executable(test_render_config_menu tests/test_render_config_menu.cpp platform/ps4/gcn8/host/render_config_menu.cpp platform/ps4/gcn8/host/frame_generator.cpp platform/ps4/gcn8/host/neural_toggle.cpp platform/ps4/gcn8/host/framebuffer_adapter.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp)
target_include_directories(test_render_config_menu PRIVATE platform/ps4/gcn8/host)
add_test(NAME render_config_menu COMMAND test_render_config_menu)

# Frame Generator decision contract (Off/2x/Auto, fail-closed)
add_executable(test_frame_generator tests/test_frame_generator.cpp platform/ps4/gcn8/host/frame_generator.cpp)
target_include_directories(test_frame_generator PRIVATE platform/ps4/gcn8/host)
add_test(NAME frame_generator COMMAND test_frame_generator)

# Frame Generator presentation gate (fail-closed, named blockers,
# plain-flip fallback, no flip/submit ABI) + A2R10G10B10 reference
add_executable(test_frame_generator_presentation tests/test_frame_generator_presentation.cpp platform/ps4/gcn8/host/frame_generator_presentation.cpp platform/ps4/gcn8/host/frame_generator.cpp platform/ps4/gcn8/host/display_overlay.cpp platform/ps4/gcn8/host/dlszika_own_neural.cpp)
target_include_directories(test_frame_generator_presentation PRIVATE platform/ps4/gcn8/host)
add_test(NAME frame_generator_presentation COMMAND test_frame_generator_presentation)

add_executable(test_frame_capture_evidence tests/test_frame_capture_evidence.cpp platform/ps4/gcn8/host/frame_capture_evidence.cpp platform/ps4/gcn8/host/frame_generator_presentation.cpp platform/ps4/gcn8/host/frame_generator.cpp platform/ps4/gcn8/host/display_overlay.cpp platform/ps4/gcn8/host/dlszika_own_neural.cpp)
target_include_directories(test_frame_capture_evidence PRIVATE platform/ps4/gcn8/host)
add_test(NAME frame_capture_evidence COMMAND test_frame_capture_evidence)

# FG synthesis executor (fail-closed, never presents)
add_executable(test_frame_generator_executor tests/test_frame_generator_executor.cpp platform/ps4/gcn8/host/frame_generator_executor.cpp platform/ps4/gcn8/host/frame_generator_presentation.cpp platform/ps4/gcn8/host/frame_generator.cpp platform/ps4/gcn8/host/display_overlay.cpp platform/ps4/gcn8/host/dlszika_own_neural.cpp)
target_include_directories(test_frame_generator_executor PRIVATE platform/ps4/gcn8/host)
add_test(NAME frame_generator_executor COMMAND test_frame_generator_executor)
add_executable(test_fg_block_synthesis tests/test_fg_block_synthesis.cpp platform/ps4/gcn8/host/frame_generator_presentation.cpp platform/ps4/gcn8/host/frame_generator.cpp platform/ps4/gcn8/host/display_overlay.cpp platform/ps4/gcn8/host/dlszika_own_neural.cpp)
target_include_directories(test_fg_block_synthesis PRIVATE platform/ps4/gcn8/host)
add_test(NAME fg_block_synthesis COMMAND test_fg_block_synthesis)

# FPS bubble rasterizer into CPU staging (host-side draw logic)
add_executable(test_fps_bubble_raster tests/test_fps_bubble_raster.cpp platform/ps4/gcn8/host/fps_bubble_raster.cpp platform/ps4/gcn8/host/render_config_menu.cpp platform/ps4/gcn8/host/frame_generator.cpp platform/ps4/gcn8/host/neural_toggle.cpp platform/ps4/gcn8/host/framebuffer_adapter.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp)
target_include_directories(test_fps_bubble_raster PRIVATE platform/ps4/gcn8/host)
add_test(NAME fps_bubble_raster COMMAND test_fps_bubble_raster)

add_executable(test_gnm_cs_backend tests/test_gnm_cs_backend.cpp platform/ps4/gcn8/host/gnm_cs_backend.cpp)
target_include_directories(test_gnm_cs_backend PRIVATE platform/ps4/gcn8/host)
add_test(NAME gnm_cs_backend COMMAND test_gnm_cs_backend)

add_executable(test_gnm_device_layer tests/test_gnm_device_layer.cpp platform/ps4/gcn8/host/gnm_device_layer.cpp platform/ps4/gcn8/host/gnm_gpu_probe.cpp)
target_include_directories(test_gnm_device_layer PRIVATE platform/ps4/gcn8/host)
add_test(NAME gnm_device_layer COMMAND test_gnm_device_layer)

# Scratch assessment (19 embedded .sb need none) + hook submit gate
add_executable(test_gnm_submit_gate tests/test_gnm_submit_gate.cpp platform/ps4/gcn8/host/gnm_submit_gate.cpp platform/ps4/gcn8/host/gnm_cs_backend.cpp platform/ps4/gcn8/ps4/shader_binaries.cpp)
target_include_directories(test_gnm_submit_gate PRIVATE platform/ps4/gcn8/host platform/ps4/gcn8/ps4)
add_test(NAME gnm_submit_gate COMMAND test_gnm_submit_gate)

# Neural tile dispatch plan (scheduler + stage order + arena/fence
# budget behind the existing gates; plans only, submits nothing)
add_executable(test_neural_dispatch_plan tests/test_neural_dispatch_plan.cpp platform/ps4/gcn8/host/neural_dispatch_plan.cpp platform/ps4/gcn8/host/stage_sequence.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp platform/ps4/gcn8/host/gnm_device_layer.cpp platform/ps4/gcn8/host/gnm_submit_gate.cpp platform/ps4/gcn8/host/gnm_cs_backend.cpp platform/ps4/gcn8/host/gnm_gpu_probe.cpp)
target_include_directories(test_neural_dispatch_plan PRIVATE platform/ps4/gcn8/host)
add_test(NAME neural_dispatch_plan COMMAND test_neural_dispatch_plan)
add_executable(test_neural_wiring tests/test_neural_wiring.cpp platform/ps4/gcn8/host/neural_wiring.cpp platform/ps4/gcn8/host/neural_dispatch_plan.cpp platform/ps4/gcn8/host/stage_sequence.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp platform/ps4/gcn8/host/gnm_device_layer.cpp platform/ps4/gcn8/host/gnm_submit_gate.cpp platform/ps4/gcn8/host/gnm_cs_backend.cpp platform/ps4/gcn8/host/gnm_gpu_probe.cpp platform/ps4/gcn8/host/frame_capture_evidence.cpp platform/ps4/gcn8/host/frame_generator_presentation.cpp platform/ps4/gcn8/host/frame_generator.cpp platform/ps4/gcn8/host/display_overlay.cpp platform/ps4/gcn8/host/dlszika_own_neural.cpp)
target_include_directories(test_neural_wiring PRIVATE platform/ps4/gcn8/host)
add_test(NAME neural_wiring COMMAND test_neural_wiring)

# Flip pacing analysis + cost calibration (stages 8/9 host side)
add_executable(test_flip_pacing_calibration tests/test_flip_pacing_calibration.cpp platform/ps4/gcn8/host/flip_pacing_calibration.cpp)
target_include_directories(test_flip_pacing_calibration PRIVATE platform/ps4/gcn8/host)
add_test(NAME flip_pacing_calibration COMMAND test_flip_pacing_calibration)
add_executable(test_health_smoke tests/test_health_smoke.cpp)
target_include_directories(test_health_smoke PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME health_smoke COMMAND test_health_smoke)

# Read-only flip-hook metadata probe (no framebuffer ABI)
add_executable(test_flip_probe tests/test_flip_probe.cpp platform/ps4/gcn8/host/flip_probe.cpp)
target_include_directories(test_flip_probe PRIVATE platform/ps4/gcn8/host)
add_test(NAME flip_probe COMMAND test_flip_probe)
add_executable(test_display_buffer_probe tests/test_display_buffer_probe.cpp platform/ps4/gcn8/host/display_buffer_probe.cpp)
target_include_directories(test_display_buffer_probe PRIVATE platform/ps4/gcn8/host)
add_test(NAME display_buffer_probe COMMAND test_display_buffer_probe)
# Read-only GetFlipStatus identity probe gate/correlation/log
# format (header shared with plugin main.c; semantics unproven
# until a recording-mode device sequence correlates them)
add_executable(test_flip_status_probe tests/test_flip_status_probe.cpp)
target_include_directories(test_flip_status_probe PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME flip_status_probe COMMAND test_flip_status_probe)
# Hook-context GPU self-test submit state machine (header
# shared with plugin main.c; submit post-flip only when the
# hook sees AreSubmitsAllowed==1, single-flight, bounded)
add_executable(test_gpu_hook_submit tests/test_gpu_hook_submit.cpp)
target_include_directories(test_gpu_hook_submit PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME gpu_hook_submit COMMAND test_gpu_hook_submit)
# Display enhance dispatch gate (header shared with plugin
# main.c; queued-only, once-per-cycle, single-flight,
# exact display_submit_order_unproven blocker)
add_executable(test_gpu_display_enhance tests/test_gpu_display_enhance.cpp)
target_include_directories(test_gpu_display_enhance PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME gpu_display_enhance COMMAND test_gpu_display_enhance)
# Enhance DCB encode verification (header shared with
# plugin main.c; sentinel extents, exact budgets or no arm)
add_executable(test_gpu_enhance_encode tests/test_gpu_enhance_encode.cpp)
target_include_directories(test_gpu_enhance_encode PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME gpu_enhance_encode COMMAND test_gpu_enhance_encode)
# Bubble write gate: registration+identity+layout+scanout
# event evidence+GPU fence, all in one load/generation
add_executable(test_bubble_gate tests/test_bubble_gate.cpp)
target_include_directories(test_bubble_gate PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME bubble_gate COMMAND test_bubble_gate)
add_executable(test_overlay_budget tests/test_overlay_budget.cpp)
target_include_directories(test_overlay_budget PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME overlay_budget COMMAND test_overlay_budget)
add_executable(test_gnm_smoke tests/test_gnm_smoke.cpp)
target_include_directories(test_gnm_smoke PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME gnm_smoke COMMAND test_gnm_smoke)
add_executable(test_neural_fg_device_gate tests/test_neural_fg_device_gate.cpp)
target_include_directories(test_neural_fg_device_gate PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME neural_fg_device_gate COMMAND test_neural_fg_device_gate)
add_executable(test_pixels_probe tests/test_pixels_probe.cpp)
target_include_directories(test_pixels_probe PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME pixels_probe COMMAND test_pixels_probe)
add_executable(test_audited_export_verify tests/test_audited_export_verify.cpp)
target_include_directories(test_audited_export_verify PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME audited_export_verify COMMAND test_audited_export_verify)
add_executable(test_neural_fg_dispatch tests/test_neural_fg_dispatch.cpp)
target_include_directories(test_neural_fg_dispatch PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME neural_fg_dispatch COMMAND test_neural_fg_dispatch)
add_executable(test_neural_fg_proofs tests/test_neural_fg_proofs.cpp)
target_include_directories(test_neural_fg_proofs PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME neural_fg_proofs COMMAND test_neural_fg_proofs)
add_executable(test_boundary_own_flip tests/test_boundary_own_flip.cpp)
target_include_directories(test_boundary_own_flip PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME boundary_own_flip COMMAND test_boundary_own_flip)
add_executable(test_own_flip_exec tests/test_own_flip_exec.cpp)
target_include_directories(test_own_flip_exec PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME own_flip_exec COMMAND test_own_flip_exec)
add_executable(test_fg_pending_diag tests/test_fg_pending_diag.cpp)
target_include_directories(test_fg_pending_diag PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME fg_pending_diag COMMAND test_fg_pending_diag)
add_executable(test_fg_substitute_flip tests/test_fg_substitute_flip.cpp)
target_include_directories(test_fg_substitute_flip PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME fg_substitute_flip COMMAND test_fg_substitute_flip)
add_executable(test_fg_submit_history tests/test_fg_submit_history.cpp)
target_include_directories(test_fg_submit_history PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME fg_submit_history COMMAND test_fg_submit_history)
# FG queued-pair coherence proof (header shared with plugin
# main.c; pixels_coherent evidence path, fail-closed)
add_executable(test_fg_pair_coherence tests/test_fg_pair_coherence.cpp)
target_include_directories(test_fg_pair_coherence PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME fg_pair_coherence COMMAND test_fg_pair_coherence)
add_executable(test_fg_pipeline tests/test_fg_pipeline.cpp)
target_include_directories(test_fg_pipeline PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME fg_pipeline COMMAND test_fg_pipeline)
add_executable(test_own_flip_proof_chain tests/test_own_flip_proof_chain.cpp)
target_include_directories(test_own_flip_proof_chain PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME own_flip_proof_chain COMMAND test_own_flip_proof_chain)
add_executable(test_display_overlay tests/test_display_overlay.cpp platform/ps4/gcn8/host/display_overlay.cpp platform/ps4/gcn8/host/dlszika_own_neural.cpp platform/ps4/gcn8/host/fps_bubble_raster.cpp platform/ps4/gcn8/host/render_config_menu.cpp platform/ps4/gcn8/host/frame_generator.cpp platform/ps4/gcn8/host/neural_toggle.cpp platform/ps4/gcn8/host/framebuffer_adapter.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp)
target_include_directories(test_display_overlay PRIVATE platform/ps4/gcn8/host)
add_test(NAME display_overlay COMMAND test_display_overlay)

add_executable(test_menu_input tests/test_menu_input.cpp)
add_test(NAME menu_input COMMAND test_menu_input)

add_executable(test_pad_suppress tests/test_pad_suppress.cpp)
target_include_directories(test_pad_suppress PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME pad_suppress COMMAND test_pad_suppress)
add_executable(test_pad_got_hook tests/test_pad_got_hook.cpp)
target_include_directories(test_pad_got_hook PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME pad_got_hook COMMAND test_pad_got_hook)

# PRX bridge seam (host contracts behind the plugin C ABI)
add_executable(test_nr_runtime_bridge tests/test_nr_runtime_bridge.cpp platform/ps4/goldhen/plugin/nr_runtime_bridge.cpp platform/ps4/gcn8/host/plugin_runtime_contract.cpp platform/ps4/gcn8/host/stage_sequence.cpp platform/ps4/gcn8/host/render_config_menu.cpp platform/ps4/gcn8/host/frame_generator.cpp platform/ps4/gcn8/host/frame_generator_presentation.cpp platform/ps4/gcn8/host/frame_generator_executor.cpp platform/ps4/gcn8/host/neural_toggle.cpp platform/ps4/gcn8/host/framebuffer_adapter.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp platform/ps4/gcn8/host/gnm_cs_backend.cpp platform/ps4/gcn8/host/gnm_device_layer.cpp platform/ps4/gcn8/host/gnm_submit_gate.cpp platform/ps4/gcn8/host/gnm_gpu_probe.cpp platform/ps4/gcn8/host/gnm_enhance_dispatch.cpp platform/ps4/gcn8/host/flip_pacing_calibration.cpp platform/ps4/gcn8/host/flip_probe.cpp platform/ps4/gcn8/host/display_buffer_probe.cpp platform/ps4/gcn8/host/display_overlay.cpp platform/ps4/gcn8/host/dlszika_own_neural.cpp platform/ps4/gcn8/host/fps_bubble_raster.cpp platform/ps4/gcn8/ps4/shader_binaries.cpp)
target_include_directories(test_nr_runtime_bridge PRIVATE platform/ps4/gcn8/host platform/ps4/gcn8/ps4 platform/ps4/goldhen/plugin)
add_test(NAME nr_runtime_bridge COMMAND test_nr_runtime_bridge)
# Bubble proof source-order contract (main.c flip thread has
# no host executable; behavioral half is nr_runtime_bridge).
find_program(PNE_PYTHON3 python3)
if(PNE_PYTHON3)
  add_test(NAME bubble_proof_contract
    COMMAND ${PNE_PYTHON3} tests/test_bubble_proof_contract.py
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  add_test(NAME component_status_contract
    COMMAND ${PNE_PYTHON3} tests/test_component_status_contract.py
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  add_test(NAME menu_install_path_contract
    COMMAND ${PNE_PYTHON3} tests/test_menu_install_path_contract.py
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  add_test(NAME plugin_load_inert_contract
    COMMAND ${PNE_PYTHON3} tests/test_plugin_load_inert_contract.py
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()

# block_final monolithic vs staged decomposition equivalence (host QA)
add_executable(test_block_final_stage_equivalence tests/test_block_final_stage_equivalence.cpp platform/ps4/gcn8/host/block_final_reference.cpp)
target_include_directories(test_block_final_stage_equivalence PRIVATE platform/ps4/gcn8/host)
add_test(NAME block_final_stage_equivalence COMMAND test_block_final_stage_equivalence)

# Remaining decomposed blocks: monolithic vs staged equivalence (host QA)
foreach(block input fused vit split_512)
  add_executable(test_block_${block}_stage_equivalence tests/test_block_${block}_stage_equivalence.cpp platform/ps4/gcn8/host/block_${block}_reference.cpp)
  target_include_directories(test_block_${block}_stage_equivalence PRIVATE platform/ps4/gcn8/host)
  add_test(NAME block_${block}_stage_equivalence COMMAND test_block_${block}_stage_equivalence)
endforeach()

# GCN8 compute pipeline (host-side structural validation)
# test_gcn8_compute_pipeline only tests resource_table_contract.h functions, not compute_pipeline.cpp
add_executable(test_gcn8_compute_pipeline tests/test_gcn8_compute_pipeline.cpp platform/ps4/gcn8/host/resource_table_contract.cpp)
target_include_directories(test_gcn8_compute_pipeline PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} platform/ps4/gcn8/host)
add_test(NAME gcn8_compute_pipeline COMMAND test_gcn8_compute_pipeline)

# GCN8 neural inference (host-side structural validation)
# test_gcn8_neural_inference only tests shader_binaries, block_graph, resource_table_contract - not PS4 code
# Only built when NOT in host-test mode (depends on PS4 headers via platform/ps4/gcn8/ps4)
if(NOT PNE_HOST_TEST)
    add_executable(test_gcn8_neural_inference tests/test_gcn8_neural_inference.cpp)
    target_include_directories(test_gcn8_neural_inference PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} platform/ps4/gcn8/ps4 platform/ps4/gcn8/host)
    target_link_libraries(test_gcn8_neural_inference PRIVATE pne_telemetry)
    add_test(NAME gcn8_neural_inference COMMAND test_gcn8_neural_inference)
endif()

# GCN8 shader binaries validation (embedded .sb registry; header is
# standalone, so this also runs in host-test mode)
add_executable(test_gcn8_shader_binaries tests/test_gcn8_shader_binaries.cpp platform/ps4/gcn8/ps4/shader_binaries.cpp)
target_include_directories(test_gcn8_shader_binaries PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} platform/ps4/gcn8/ps4)
add_test(NAME gcn8_shader_binaries COMMAND test_gcn8_shader_binaries)

# GCN8 block graph validation
# Only built when NOT in host-test mode (depends on PS4 headers via block_graph.h -> weight_loader.h -> compute_pipeline.h)
if(NOT PNE_HOST_TEST)
    add_executable(test_gcn8_block_graph tests/test_gcn8_block_graph.cpp platform/ps4/gcn8/ps4/block_graph.cpp)
    target_include_directories(test_gcn8_block_graph PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} platform/ps4/gcn8/ps4 platform/ps4/gcn8/host)
    add_test(NAME gcn8_block_graph COMMAND test_gcn8_block_graph)
endif()

# GCN8 descriptor validation
# Only built when NOT in host-test mode (depends on PS4 headers)
if(NOT PNE_HOST_TEST)
    add_executable(test_gcn8_descriptors tests/test_gcn8_descriptors.cpp platform/ps4/gcn8/ps4/weight_parser.cpp platform/ps4/gcn8/ps4/block_graph.cpp platform/ps4/gcn8/ps4/neural_inference.cpp platform/ps4/gcn8/ps4/compute_pipeline.cpp platform/ps4/gcn8/ps4/shader_binaries.cpp platform/ps4/gcn8/host/resource_table_contract.cpp)
    target_include_directories(test_gcn8_descriptors PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} platform/ps4/gcn8/ps4 platform/ps4/gcn8/host)
    add_test(NAME gcn8_descriptors COMMAND test_gcn8_descriptors)
endif()

# GCN8 weight loader validation
# The weight_parser.cpp uses a manual JSON parser (no cJSON dependency required)
# Only built when NOT in host-test mode (depends on PS4 headers via weight_parser.h -> weight_loader.h -> compute_pipeline.h)
if(NOT PNE_HOST_TEST)
    add_executable(test_gcn8_weight_loader tests/test_gcn8_weight_loader.cpp platform/ps4/gcn8/ps4/weight_parser.cpp)
    target_include_directories(test_gcn8_weight_loader PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} platform/ps4/gcn8/ps4 platform/ps4/gcn8/host)
    add_test(NAME gcn8_weight_loader COMMAND test_gcn8_weight_loader)
endif()

# GCN8 GNM host->device transfer validation
# Only built when NOT in host-test mode (depends on PS4 headers)
if(NOT PNE_HOST_TEST)
    add_executable(test_gnm_host_device_transfer tests/test_gnm_host_device_transfer.cpp platform/ps4/gcn8/ps4/weight_parser.cpp platform/ps4/gcn8/ps4/block_graph.cpp platform/ps4/gcn8/ps4/neural_inference.cpp platform/ps4/gcn8/ps4/compute_pipeline.cpp platform/ps4/gcn8/host/resource_table_contract.cpp)
    target_include_directories(test_gnm_host_device_transfer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} platform/ps4/gcn8/ps4 platform/ps4/gcn8/host)
    add_test(NAME gnm_host_device_transfer COMMAND test_gnm_host_device_transfer)
endif()

# GCN8 CPU reference implementation
# Only built when NOT in host-test mode (depends on PS4 headers via platform/ps4/gcn8/ps4)
if(NOT PNE_HOST_TEST)
    add_executable(test_cpu_reference tests/test_cpu_reference.cpp)
    target_include_directories(test_cpu_reference PRIVATE include platform/ps4/gcn8/ps4)
    target_link_libraries(test_cpu_reference PRIVATE pne_telemetry)
    add_test(NAME cpu_reference COMMAND test_cpu_reference)
endif()

# Vulkan backend structural validation
# Only built when NOT in host-test mode (depends on PS4 headers via platform/ps4/gcn8/ps4)
if(NOT PNE_HOST_TEST)
    add_executable(test_vulkan_backend tests/test_vulkan_backend.cpp)
    target_include_directories(test_vulkan_backend PRIVATE include platform/ps4/gcn8/ps4)
    # Note: Vulkan library not linked - this is structural validation only
    add_test(NAME vulkan_backend COMMAND test_vulkan_backend)
endif()

# Own-surface image_enhance dispatch descriptor/user-data contract
add_executable(test_gnm_enhance_dispatch tests/test_gnm_enhance_dispatch.cpp platform/ps4/gcn8/host/gnm_enhance_dispatch.cpp)
target_include_directories(test_gnm_enhance_dispatch PRIVATE platform/ps4/gcn8/host)
add_test(NAME gnm_enhance_dispatch COMMAND test_gnm_enhance_dispatch)

# GPU image_enhance self-test, host proof (NR v15 frente 2):
# the .comp transliterated in gpu_enhance_simulator.cpp runs
# the bridge-prepared dispatch over the pattern surface and
# must verify 4096/4096 bit-exact vs the CPU reference
# (mismatches=0), plus a differential sweep over both
# formats, edge pixels and the param grid. Same bridge
# sources as test_nr_runtime_bridge, plus the simulator.
add_executable(test_gpu_enhance_selftest tests/test_gpu_enhance_selftest.cpp platform/ps4/goldhen/plugin/nr_runtime_bridge.cpp platform/ps4/gcn8/host/plugin_runtime_contract.cpp platform/ps4/gcn8/host/stage_sequence.cpp platform/ps4/gcn8/host/render_config_menu.cpp platform/ps4/gcn8/host/frame_generator.cpp platform/ps4/gcn8/host/frame_generator_presentation.cpp platform/ps4/gcn8/host/frame_generator_executor.cpp platform/ps4/gcn8/host/neural_toggle.cpp platform/ps4/gcn8/host/framebuffer_adapter.cpp platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp platform/ps4/gcn8/host/gnm_cs_backend.cpp platform/ps4/gcn8/host/gnm_device_layer.cpp platform/ps4/gcn8/host/gnm_submit_gate.cpp platform/ps4/gcn8/host/gnm_gpu_probe.cpp platform/ps4/gcn8/host/gnm_enhance_dispatch.cpp platform/ps4/gcn8/host/gpu_enhance_simulator.cpp platform/ps4/gcn8/host/flip_pacing_calibration.cpp platform/ps4/gcn8/host/flip_probe.cpp platform/ps4/gcn8/host/display_buffer_probe.cpp platform/ps4/gcn8/host/display_overlay.cpp platform/ps4/gcn8/host/dlszika_own_neural.cpp platform/ps4/gcn8/host/fps_bubble_raster.cpp platform/ps4/gcn8/ps4/shader_binaries.cpp)
target_include_directories(test_gpu_enhance_selftest PRIVATE platform/ps4/gcn8/host platform/ps4/gcn8/ps4 platform/ps4/goldhen/plugin)
add_test(NAME gpu_enhance_selftest COMMAND test_gpu_enhance_selftest)

# Packed-v1 model loader (fail-closed mirror of
# tools/validate_model_manifest.py; host-side, synthetic fixtures)
add_executable(test_packed_model_loader tests/test_packed_model_loader.cpp platform/ps4/gcn8/host/packed_model_loader.cpp)
target_include_directories(test_packed_model_loader PRIVATE platform/ps4/gcn8/host)
# The reference-sized fixture SHA-256-hashes a 147,683,778-byte stage;
# at -O0 that alone takes ~12 s. Optimize this target like any
# production build that hashes the real stage.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_packed_model_loader PRIVATE -O2)
endif()
add_test(NAME packed_model_loader COMMAND test_packed_model_loader)

# block_upsample CPU reference: evidenced shapes/sizes only,
# semantics gate stays closed (host QA, no dispatch change)
add_executable(test_block_upsample_reference tests/test_block_upsample_reference.cpp platform/ps4/gcn8/host/block_upsample_reference.cpp)
target_include_directories(test_block_upsample_reference PRIVATE platform/ps4/gcn8/host)
add_test(NAME block_upsample_reference COMMAND test_block_upsample_reference)

# DLSZIKA: neural cedido DLSZIKA, loader 67/157 + transicao
add_executable(test_ceded_neural tests/test_ceded_neural.cpp platform/ps4/gcn8/host/ceded_neural.cpp platform/ps4/gcn8/host/packed_model_loader.cpp)
target_include_directories(test_ceded_neural PRIVATE platform/ps4/gcn8/host)
add_test(NAME ceded_neural COMMAND test_ceded_neural)

# DLSZIKA CPU executor kernels (dispatch of ceded graph stays
# gated on evidenced semantics; kernels take explicit attrs)
add_executable(test_dlszika_executor tests/test_dlszika_executor.cpp platform/ps4/gcn8/host/dlszika_executor.cpp)
target_include_directories(test_dlszika_executor PRIVATE platform/ps4/gcn8/host)
add_test(NAME dlszika_executor COMMAND test_dlszika_executor)

# PM4-direct candidate encoder/validator (gated, no submit)
add_executable(test_pm4_direct tests/test_pm4_direct.cpp)
target_include_directories(test_pm4_direct PRIVATE platform/ps4/goldhen/plugin)
add_test(NAME pm4_direct COMMAND test_pm4_direct)

# DLSZIKA own fixed-weight residual MLP (no ceded graph dependency)
add_executable(test_dlszika_own_neural tests/test_dlszika_own_neural.cpp platform/ps4/gcn8/host/dlszika_own_neural.cpp)
target_include_directories(test_dlszika_own_neural PRIVATE platform/ps4/gcn8/host)
add_test(NAME dlszika_own_neural COMMAND test_dlszika_own_neural)

# Automation launch request + screenshot surface qualification
add_executable(test_launch_screenshot tests/test_launch_screenshot.cpp)
add_test(NAME launch_screenshot COMMAND test_launch_screenshot)
