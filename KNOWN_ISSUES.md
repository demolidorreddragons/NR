# Known Issues & Limitations

_Last updated: 2026-11-29_

---

## 🔴 Critical (Blockers)

### 1. Title ID Detection Not Implemented
**File:** `main_integrated.c:88`
```c
uint32_t title_id = 0;  // TODO: Get from process info
```
**Impact:** Adapter selection fails → falls back to Generic (may miss MVs/depth)
**Fix:** Implement `sceKernelGetProcessTitleId()` or parse from GNM context

### 2. GNM Device Acquisition
**File:** `main_integrated.c:250`
```c
g_gnm_device = sceGnmGetDevice();  // Hypothetical API
```
**Impact:** PRX fails to initialize on real hardware
**Fix:** Use proper GoldHEN GNM hook to get device from game process

### 3. Hook Installation API
**File:** `main_integrated.c:306`
```c
g_gnm_hook_id = sceGnmHookSubmitAndFlip(gnm_hook_callback, nullptr);
```
**Impact:** Frame capture never triggers
**Fix:** Verify GoldHEN 2.4b18.14 hook API (`sceGnmHookSubmitAndFlip` vs `sceGnmHookPresent`)

---

## 🟠 High Priority

### 4. Shader Compilation Untested
**Status:** 9 `.comp` files written, but `psbc` pipeline untested
**Risk:** GCN 4.0 ISA differences, register pressure, LDS usage
**Test:** Run Tarefa 0.3 on Linux with OpenOrbis

### 5. Push Constant Layout Mismatch
**File:** `neural_inference.cpp:pack_push_constants`
- CPU packs: `int64`, `double`, arrays sequentially
- GPU shader expects: specific `set`/`binding` layout
**Risk:** Garbage values in shaders → wrong output
**Fix:** Define explicit push constant struct in GLSL + C, verify alignment

### 6. Descriptor Binding Indices
**File:** `neural_inference.cpp:build_plan`
```c
step->srv_base_binding = srv_counter++;
step->uav_base_binding = uav_counter++;
```
**Risk:** Bindings don't match pipeline layout (`PneComputePipelineDesc::layout`)
**Fix:** Generate pipeline layout from manifest, match exactly

### 7. Texture Format Handling
**File:** `framebuffer_capture.cpp` (extraction)
- Assumes `R16G16_FLOAT` for MVs, `R32_FLOAT` for depth
- Games use: `R16G16B16A16_FLOAT`, `R10G10B10A2`, `R11G11B10F`
**Risk:** Corrupted capture → garbage neural input
**Fix:** Per-adapter format detection + conversion shaders

### 8. Motion Vector Scale Factor
**File:** `framebuffer_capture.hpp:107` `mv_scale_factor`
- Each engine encodes MVs differently (pixels/frame vs normalized)
**Risk:** Temporal stability broken → ghosting/flicker
**Fix:** Calibrate per title (Decima: 1.0, UE4: 0.5, Unity: varies)

---

## 🟡 Medium Priority

### 9. Ping-Pong Buffer Aliasing
**File:** `neural_inference.cpp:860`
```c
PneBuffer* scratch = impl->ping_pong_buffers[impl->ping_pong_index];
// All outputs bind to SAME buffer!
```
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

### 12. Attention Kernel Variants
**File:** `neural_inference.cpp:589-602`
```c
if (strcmp(op_type, "Attention") == 0) return pne_kernel_attention_qkv;
```
**Risk:** Single kernel for QKV + Scores + Output (3 distinct passes)
**Fix:** Split into 3 kernels, chain in execution plan

### 13. LayerNorm Axis Handling
**File:** `shaders/layernorm.comp`
**Risk:** Assumes normalize over last dim (C), but some blocks norm over H×W
**Fix:** Add `axis` attribute to manifest, branch in shader

### 14. Telemetry CSV Format
**File:** `telemetry.cpp`
**Risk:** Fixed columns, no schema version → breaks analysis tools on update
**Fix:** Add header row with version + column names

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
| PRX loads without kernel panic | ❌ | Needs Title ID + GNM device fix |
| L3+L1+△ toggles neural | ❌ | Needs hook working |
| Frame capture produces valid CSV | ❌ | Needs adapter + format fix |
| Neural inference runs 1 frame | ❌ | Needs shader + descriptor fix |
| Latency < 16ms (60fps) | ❌ | Needs profiling |
| No GPU hangs 30min stress | ❌ | Needs barrier audit |
| SSIM > 0.95 vs native | ❌ | Needs reference implementation |
| FP8 mode works | ❌ | Needs integration |
| Decima adapter (GoW, GoT) | ❌ | Needs title testing |
| UE4 adapter (Days Gone) | ❌ | Needs title testing |
| Unity adapter | ❌ | Needs title testing |

---

## 📝 Fix Priority Order

1. **Title ID + GNM device + Hook API** (Critical path)
2. **Shader compile test + fix ISA issues**
3. **Push constant / descriptor layout alignment**
4. **Adapter format detection + MV scaling**
5. **Ping-pong aliasing fix**
6. **Async compute queue + fence sync**
7. **FP8 + Attention kernel splits**
8. **Telemetry schema versioning**
9. **Profiler integration**
10. **Multi-title testing matrix**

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