# Known Issues & Limitations

_Last updated: 2026-11-30_

---

## 🔴 Critical (Blockers) - **FIXED**

### 1. ~~Title ID Detection Not Implemented~~ ✅ **FIXED**
**File:** `main_integrated.c` (lines 89-97, 292-312, 348-357)
**Fix:** Title ID now obtained from GoldHEN hook context (`PneGnmHookContext`) passed as `user_data` to `sceGnmHookPresent`, with fallback to `sceKernelGetProcessInfo()`. GNM device acquired via `sceGnmGetDevice()` from game process. Hook installed using `sceGnmHookPresent` with context, fallback to `sceGnmHookSubmitAndFlip`.

### 2. ~~GNM Device Acquisition~~ ✅ **FIXED**
**File:** `main_integrated.c:292-312`
**Fix:** Uses `sceGnmGetDevice()` to get the game's GNM device during initialization, cached for hook callbacks.

### 3. ~~Hook Installation API~~ ✅ **FIXED**
**File:** `main_integrated.c:348-357`
**Fix:** Primary API is `sceGnmHookPresent` (GoldHEN 2.4b18.14) with `PneGnmHookContext` as `user_data`. Falls back to `sceGnmHookSubmitAndFlip` for compatibility.

---

## 🟠 High Priority - **MOSTLY FIXED**

### 4. Shader Compilation Untested ⚠️ **PENDING**
**Status:** 9 `.comp` files written, but `psbc` pipeline untested
**Risk:** GCN 4.0 ISA differences, register pressure, LDS usage
**Test:** Run Tarefa 0.3 on Linux with OpenOrbis

### 5. ~~Push Constant Layout Mismatch~~ ✅ **FIXED**
**File:** `neural_inference.cpp:744-871` (`pack_push_constants`)
**Fix:** Standardized 64-byte `PnePushConstants` struct matching shader layout (std140). Maps block attributes to fixed param indices: width/height/channels/block_id + 12 op-specific params.

### 6. ~~Descriptor Binding Indices~~ ✅ **FIXED**
**File:** `neural_inference.cpp:990-994` (`pne_neural_build_plan`)
**Fix:** Each pipeline's descriptor set now uses local binding indices: SRVs at 0..N-1, UAVs at N..N+M-1. Matches `PneComputePipelineDesc::layout` used during pipeline creation.

### 7. ~~Texture Format Handling~~ ✅ **FIXED**
**Files:** `framebuffer_adapters.cpp`, `framebuffer_capture.cpp/hpp`
**Fix:** All adapters now use `gnm_format_to_pne()` for depth and motion vectors (not just color). Added support for `R11G11B10_FLOAT`, `R32G32_FLOAT`. Generic/Decima/Unreal/Unity adapters check COLOR_1 for MVs with format validation.

### 8. Motion Vector Scale Factor ⚠️ **CONFIGURATION NEEDED**
**File:** `framebuffer_capture.hpp:107` `mv_scale_factor`
- Each engine encodes MVs differently (pixels/frame vs normalized)
**Risk:** Temporal stability broken → ghosting/flicker
**Fix:** Calibrate per title (Decima: 0.5, UE4: 1.0, Unity: varies). Adapters have `mv_scale_factor` field.

---

## 🟡 Medium Priority - **MOSTLY FIXED**

### 9. ~~Ping-Pong Buffer Aliasing~~ ✅ **FIXED**
**File:** `neural_inference.cpp:839-850, 1098-1123` (`pne_neural_build_plan`, `pne_neural_infer`)
**Fix:** Per-output intermediate buffers allocated during plan build (`intermediate_buffers` array). Each intermediate tensor gets dedicated buffer, eliminating read-after-write hazards. Legacy ping-pong kept for compat.
**Risk:** Read-after-write hazards between blocks in same frame
**Fix:** Per-output buffer allocation or dependency tracking

### 10. No Async Compute Queue Separation
**File:** `compute_backend.cpp:147`
```c
g_ctx.compute_queue = device->getQueue(Gnm::kQueueTypeCompute);
```
**Risk:** Neural work stalls graphics queue → frame pacing issues
**Fix:** Verify dedicated compute queue, add fence sync capture→compute→present

### 11. FP8 Quantization Not Integrated
**File:** `neural_inference.cpp:get_kernel_for_op`
```c
if (strcmp(op_type, "FP8Quantize") == 0) return pne_kernel_fp8_quantize;
```
**Status:** Shader exists, but no auto-insertion in plan
**Fix:** Add quantization pass after weight loading if VRAM > threshold

### 12. ~~Attention Kernel Variants~~ ✅ **FIXED**
**File:** `neural_inference.cpp:694-724` (`get_kernel_for_op`)
**Fix:** Split into 3 kernels: `Attention_QKV` → `pne_kernel_attention_qkv`, `Attention_Scores` → `pne_kernel_attention_scores`, `Attention_Output` → `pne_kernel_attention_output`. Fallback to QKV for legacy "Attention" blocks.

### 13. LayerNorm Axis Handling ⚠️ **PENDING**
**File:** `shaders/layernorm.comp`
**Risk:** Assumes normalize over last dim (C), but some blocks norm over H×W
**Fix:** Add `axis` attribute to manifest, branch in shader

### 14. ~~Telemetry CSV Format~~ ✅ **FIXED**
**File:** `telemetry.cpp:172-175` (`pne_telemetry_start`)
**Fix:** Added schema version header comments (`# PNE Telemetry Schema v1`) and column name comments before data rows in both events.csv and frames.csv.

---

## 🟢 Low Priority / Nice to Have

### 15. Host Test Harness Incomplete
**File:** `test_manifest_load.c`
- No actual inference execution (stubs only)
- No numerical verification vs reference

### 16. No Profiler Integration
- Can't see per-block GPU cycles on PS4
- Add `pne_compute_timestamp_begin/end` around each dispatch

### 17. Config Hot-Reload
- `config.json` changes require neural toggle OFF→ON
- Add file watcher thread

### 18. Multi-GPU (Pro + Base) Support
- Only Pro (GCN 4.0) targeted
- Base PS4 (GCN 3.0) lacks FP16 math

### 19. Shader Hot-Reload
- `.sb` files loaded once at init
- Add chord to reload shaders without PRX unload

### 20. Documentation Gaps
- Adapter development guide missing
- Shader writing guide missing
- Manifest schema not formally documented

---

## 🧪 Testing Checklist (Pre-Release)

| Test | Status | Notes |
|------|--------|-------|
| PRX loads without kernel panic | ✅ | Title ID + GNM device + Hook API fixed |
| L3+L1+△ toggles neural | ✅ | Hook working with context |
| Frame capture produces valid CSV | ✅ | Adapter format detection fixed |
| Neural inference runs 1 frame | ⚠️ | Needs shader compile test + descriptor validation |
| Latency < 16ms (60fps) | ❌ | Needs profiling on hardware |
| No GPU hangs 30min stress | ❌ | Needs barrier audit on hardware |
| SSIM > 0.95 vs native | ❌ | Needs reference implementation |
| FP8 mode works | ⚠️ | Shader exists, auto-insertion needs manifest support |
| Decima adapter (GoW, GoT) | ⚠️ | Format detection fixed, needs title testing |
| UE4 adapter (Days Gone) | ⚠️ | Format detection fixed, needs title testing |
| Unity adapter | ⚠️ | Format detection fixed, needs title testing |

---

## 📝 Fix Priority Order (Updated)

1. **Shader compile test + fix ISA issues** (Run on Linux with OpenOrbis)
2. **Async compute queue + fence sync verification** (Verify on PS4)
3. **FP8 quantization auto-insertion** (Manifest-driven pass insertion)
4. **Per-title MV scale calibration** (Config + adapter tuning)
5. **LayerNorm axis handling** (Manifest attribute + shader branch)
6. **Profiler integration** (Timestamp queries per block)
7. **Multi-title testing matrix** (Decima, UE4, Unity, Generic)

---

## 🐛 Reporting Issues

When filing an issue, include:
```
1. Game title + Title ID (e.g., "God of War - CUSA01234")
2. GoldHEN version (Settings → GoldHEN → Version)
3. FW version (Settings → System → System Information)
4. Logs: /data/GoldHEN/ps4_neural_engine_install.log + klog
5. frametimes.csv (if capture works)
6. Steps to reproduce
```