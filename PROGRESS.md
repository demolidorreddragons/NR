# PS4 Neural Engine - Project Progress

## General Objective
Implement DLSS-like neural upscaling on PS4 Pro (OpenDLSS-NR 310.8.3) via GoldHEN PRX plugin with GNM async compute shaders.

## Completed Stages (Code Fixes)

### 1. Critical Blockers Fixed (main_integrated.c)
- ✅ **Title ID Detection**: Now uses GoldHEN hook context (`PneGnmHookContext`) passed via `user_data` to `sceGnmHookPresent`, with fallback to `sceKernelGetProcessInfo()`
- ✅ **GNM Device Acquisition**: Uses `sceGnmGetDevice()` from game process during initialization
- ✅ **Hook Installation API**: Primary `sceGnmHookPresent` with context, fallback to `sceGnmHookSubmitAndFlip`

### 2. High-Priority Issues Fixed (neural_inference.cpp)
- ✅ **Push Constant Layout**: Standardized 64-byte `PnePushConstants` struct (std140) matching shader layout
- ✅ **Descriptor Binding Indices**: Per-pipeline local bindings (SRVs at 0..N-1, UAVs at N..N+M-1)
- ✅ **Ping-Pong Buffer Aliasing**: Per-output intermediate buffers allocated during plan build
- ✅ **Attention Kernel Split**: Three separate kernels (QKV, Scores, Output) with dispatch helpers

### 3. Texture Format Handling Fixed (framebuffer_adapters.cpp, framebuffer_capture.cpp/hpp)
- ✅ All adapters (Generic, Decima, Unreal, Unity) use `gnm_format_to_pne()` for depth and MVs
- ✅ Added support for `R11G11B10_FLOAT`, `R32G32_FLOAT` formats
- ✅ COLOR_1 check for motion vectors with format validation

### 4. Telemetry CSV Schema Versioning (telemetry.cpp)
- ✅ Added `# PNE Telemetry Schema v1` header comments to events.csv and frames.csv

### 5. New Shader Files Created
- ✅ `shaders/attention_qkv.comp` - QKV projection
- ✅ `shaders/attention_scores.comp` - Attention scores (Q*K^T)
- ✅ `shaders/attention_output.comp` - Weighted sum (scores*V)

### 6. Build System Updated (CMakeLists.txt)
- ✅ Added three attention shaders to build pipeline

### 7. Host Test Harness Completed
- ✅ `pne_neural_get_plan()` - Returns proper execution plan structure
- ✅ `pne_neural_dump_plan()` - Dumps execution plan to file for debugging
- ✅ test_manifest_load.c already includes new attention kernel stubs

### 8. Documentation Updated
- ✅ KNOWN_ISSUES.md updated with fix status
- ✅ PROGRESS.md created

## Pending Tasks (Require Linux/OpenOrbis or PS4 Hardware)

### Phase 0: Local Validation (Linux with OpenOrbis SDK)
- [ ] Verify OpenOrbis toolchain installation
- [ ] CMake configure test
- [ ] Shader compilation pipeline test (glslangValidator + PSBC)
- [ ] PRX build test
- [ ] Host unit test (manifest loading, weights validation)

### Phase 1: Deploy & Smoke Test on PS4 Pro (FW 14.02)
- [ ] FTP setup on PS4
- [ ] PRX load via GoldHEN
- [ ] Controller chord verification (L3+L1+Triangle)
- [ ] Frame capture test (telemetry CSV)

### Phase 2: Neural Inference Pipeline
- [ ] Weights loading + SHA-256 validation
- [ ] Execution plan build (106 steps)
- [ ] Input tensor binding (color, MVs, depth)
- [ ] First inference frame
- [ ] Latency measurement (< 16ms target)

### Phase 3: Optimization & Quality
- [ ] Persistent VRAM resources
- [ ] Async compute queue verification
- [ ] FP8 quantization integration
- [ ] Per-title adapter tuning

### Phase 4: Polish & Release
- [ ] UI/UX notifications
- [ ] Telemetry analysis tools
- [ ] Documentation finalization
- [ ] Release PKG build

## Known Remaining Issues (From KNOWN_ISSUES.md)
1. **Shader Compilation Untested** - Requires Linux/OpenOrbis
2. **Motion Vector Scale Factor** - Per-title calibration needed
3. **LayerNorm Axis Handling** - Manifest attribute + shader branch needed
4. **FP8 Auto-insertion** - Manifest-driven pass insertion needed
5. **Async Compute Fence Sync** - Capture→Compute→Present sync verification
6. **Profiler Integration** - Timestamp queries per block
7. **Multi-title Testing** - Decima, UE4, Unity, Generic

## Next Concrete Action
Set up Linux self-hosted runner with OpenOrbis v0.5.4 + GoldHEN Plugins SDK bcea3c7 to run Phase 0 validation.

**Self-hosted runner setup files created:**
- `.github/workflows/setup_self_hosted_runner.yml` - GitHub Actions workflow to remotely configure runner via SSH
- `tools/setup_self_hosted_runner.sh` - Standalone setup script (run on target Linux machine)
- `tools/trigger_self_hosted_build.ps1` / `.bat` - Trigger builds from Windows
- `SELF_HOSTED_RUNNER_SETUP.md` - Complete documentation

**To set up:**
1. Provision Ubuntu 22.04+ machine with sudo access
2. Generate runner token: GitHub Settings → Actions → Runners → New self-hosted runner
3. Run: `sudo ./tools/setup_self_hosted_runner.sh --token "TOKEN" --url "https://github.com/user/repo"`
4. Runner registers as service with labels: `self-hosted,linux,ps4,openorbis,goldhen`
5. Trigger builds via GitHub Actions UI or `tools/trigger_self_hosted_build.ps1`

## Files Modified
- `KNOWN_ISSUES.md` - Updated fix status
- `platform/ps4/goldhen/plugin/CMakeLists.txt` - Added attention shaders
- `platform/ps4/goldhen/plugin/main_integrated.c` - Critical blockers fixed
- `src/framebuffer_adapters.cpp` - Texture format handling fixed
- `src/framebuffer_capture.cpp` - Format mapping extended
- `src/framebuffer_capture.hpp` - New format enums
- `src/neural_inference.cpp` - Push constants, descriptor bindings, ping-pong, attention
- `src/neural_kernels.cpp` - Three attention kernels + dispatch helpers
- `src/telemetry.cpp` - CSV schema versioning
- `shaders/attention_qkv.comp` - New
- `shaders/attention_scores.comp` - New
- `shaders/attention_output.comp` - New

## Self-Hosted Runner Setup Files (New)
- `.github/workflows/setup_self_hosted_runner.yml` - Remote runner config via SSH
- `.github/workflows/build_deploy_ps4.yml` - Updated with PR validation job
- `tools/setup_self_hosted_runner.sh` - Standalone setup script
- `tools/trigger_self_hosted_build.ps1` - PowerShell trigger
- `tools/trigger_self_hosted_build.bat` - Batch trigger
- `SELF_HOSTED_RUNNER_SETUP.md` - Complete documentation