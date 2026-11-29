# PS4 Neural Engine — DLSS-like Neural Upscaling on PS4 Pro

![PS4 Pro](https://img.shields.io/badge/Target-PS4%20Pro%20(GCN%204.0)-blue)
![FW](https://img.shields.io/badge/Firmware-14.02-green)
![GoldHEN](https://img.shields.io/badge/GoldHEN-2.4b18.14%2B-orange)
![License](https://img.shields.io/badge/License-MIT-yellow)

Neural upscaling engine for PS4 Pro implementing **OpenDLSS-NR 310.8.3** architecture (71 blocks, 153 tensors, 147MB weights) via GNM async compute shaders. Runs as GoldHEN PRX plugin with controller chord activation.

---

## 🎯 Features

| Feature | Status |
|---------|--------|
| **DLSS-NR 310.8.3 model** | ✅ 106 execution steps, 153 tensors |
| **Async compute pipeline** | ✅ GNM compute queue, 3-frame flight |
| **FP16 inference** | ✅ Native GCN 4.0 FP16 math |
| **FP8 quantization (E4M3)** | ✅ Optional VRAM savings |
| **Title adapters** | ✅ Decima, Unreal 4/5, Unity, Generic |
| **Framebuffer capture** | ✅ Color + Depth + Motion Vectors |
| **Controller chords** | ✅ L3+L1+Triangle (toggle), L3+L1+Circle (telemetry) |
| **Telemetry export** | ✅ CSV + BMP captures |
| **GitHub upload (OAuth)** | ✅ Device flow |

---

## 🏗️ Architecture

```
┌─────────────────────────────────────────────────────────────┐
│                    GoldHEN PRX Plugin                       │
├─────────────────────────────────────────────────────────────┤
│  Input Thread          │  Neural Thread      │  GNM Hook    │
│  (Controller chords)   │  (Inference loop)   │  (Capture)   │
└───────────┬────────────┴─────────┬────────────┴──────┬──────┘
            │                      │                   │
            ▼                      ▼                   ▼
    ┌───────────────┐    ┌─────────────────┐   ┌───────────────┐
    │  Telemetry    │    │  Compute Backend │   │Frame Capture  │
    │  (CSV/BMP)    │    │  (Pipelines,     │   │(Adapters:     │
    │               │    │   Descriptors,   │   │ Decima, UE4,  │
    │               │    │   Sync, Buffers) │   │ Unity, Gen)   │
    └───────────────┘    └────────┬────────┘   └───────────────┘
                                  │
                    ┌─────────────┴─────────────┐
                    ▼                           ▼
            ┌─────────────┐             ┌─────────────┐
            │  Neural     │             │  7 Shaders  │
            │  Inference  │             │  (.sb GCN4) │
            │  (106 steps)│             │             │
            └─────────────┘             └─────────────┘
```

---

## 📋 Requirements

### Host (Build Machine)
- **Linux** (Ubuntu 22.04+ recommended) or **WSL2**
- **OpenOrbis SDK v0.5.4** → `/opt/openorbis`
- **GoldHEN Plugins SDK** commit `bcea3c7` → `/opt/gh_plugins`
- **CMake 3.20+**, **Python 3**, **Git**
- `glslangValidator` (Vulkan SDK) + `psbc` (from OpenOrbis)

### Target (PS4 Pro)
- **FW 14.02** (tested)
- **GoldHEN 2.4b18.14+**
- **~200MB free** on `/data`
- **FTP access** (port 2121)

### Model Files (User-Provided)
| File | Description | Source |
|------|-------------|--------|
| `manifest.json` | 106 blocks, 153 tensors, topology | Your DLSS 5 extraction |
| `weights.bin` | 147MB packed FP16 weights (SHA `36c005a3...`) | Your DLSS 5 extraction |

> ⚠️ **Weights are NVIDIA property** — this project does **not** distribute them. Extract from RenoDX DLSS 5 using provided tools.

---

## 🔨 Build Instructions

### Opção A: GitHub Actions Self-Hosted Runner (Recomendado — Windows)

**Pré-requisito no runner Linux:** OpenOrbis v0.5.4 + GoldHEN Plugins SDK bcea3c7 instalados em `/opt/openorbis` e `/opt/gh_plugins`.

```powershell
# No Windows (PowerShell) — UMA LINHA:
.\tools\trigger_build.ps1 -Ps4Ip 192.168.0.17

# Ou via batch:
.\tools\trigger_build.bat 192.168.0.17 ftp "" true main
```

Isso dispara o workflow `.github/workflows/build_deploy_ps4.yml` no seu **self-hosted runner**, que:
1. `git pull` do seu repo
2. Compila PRX + 9 shaders `.sb` (GCN 4.0) via OpenOrbis
3. Gera PKG versionado (`ps4_neural_engine_YYYYMMDD_HHMMSS.pkg`)
4. **Deploy FTP automático no PS4** → `/data/pkg/` com rotação para `/data/pkg/old/`
5. Atualiza `/data/GoldHEN/plugins.ini`

---

### Opção B: Build Local Linux/WSL2 (Manual)

```bash
# 1. Setup Toolchain (uma vez)
git clone --branch v0.5.4 https://github.com/OpenOrbis/OpenOrbis.git /opt/openorbis
source /opt/openorbis/environment.sh
git clone https://github.com/GoldHEN/GoldHEN_Plugins_SDK.git /opt/gh_plugins
cd /opt/gh_plugins && git checkout bcea3c7

# 2. Modelos (SEUS arquivos RenoDX DLSS 5)
mkdir -p models
cp /seu/manifest.json models/
cp /seu/WEIGHTS_HT_1033.bin models/weights.bin

# 3. Build PRX + Shaders
cd platform/ps4/goldhen/plugin
mkdir build && cd build
cmake -DCMAKE_TOOLCHAIN_FILE=/opt/openorbis/toolchain.cmake -DGOLDHEN_PLUGIN_SDK=/opt/gh_plugins ..
cmake --build . --target package -j$(nproc)

# 4. Build PKG + Deploy
cd ../../..
./tools/build_pkg.sh --ftp 192.168.0.17
```

### 5. Host Test (No PS4 Required)

```bash
mkdir build_host && cd build_host
cmake ../..
make pne_host_test
./pne_host_test ../models/manifest.json ../models/weights.bin
```

Validates: manifest parsing, weights loading, SHA-256, execution plan building.

---

## 🎮 Deploy & Usage

### Opção A: GitHub Actions Self-Hosted Runner (Automático — Windows)

```powershell
# No Windows — UMA LINHA compila no runner Linux e deploya no PS4:
.\tools\trigger_build.ps1 -Ps4Ip 192.168.0.17
```

**O workflow faz tudo automaticamente no runner Linux:**
1. `git pull` → compila PRX + 9 shaders `.sb` (GCN 4.0)
2. Gera PKG versionado
3. **Deploy FTP no PS4** → `/data/pkg/` com rotação para `/data/pkg/old/`
4. Atualiza PRX, shaders, models, `plugins.ini`

### Opção B: Build Local + Deploy Automático (Linux/WSL2)

```bash
./tools/build_pkg.sh --ftp 192.168.0.17
# ou
./tools/deploy_pkg.sh 192.168.0.17
```

### Opção C: Manual FTP (Step by Step)

```bash
ftp 192.168.0.17 2121

# Create directories
mkdir /data/pkg
mkdir /data/pkg/old
mkdir /data/GoldHEN/plugins
mkdir /data/PS4NeuralEngine
mkdir /data/PS4NeuralEngine/model
mkdir /data/PS4NeuralEngine/shaders
mkdir /data/PS4NeuralEngine/captures

# Upload PKG (GoldHEN Package Installer reads from /data/pkg/)
put build/ps4_neural_engine_latest.pkg /data/pkg/ps4_neural_engine_latest.pkg

# Upload PRX + shaders + models
put build/ps4_neural_engine.prx /data/GoldHEN/plugins/
put build/shaders/*.sb /data/PS4NeuralEngine/shaders/
put models/manifest.json /data/PS4NeuralEngine/model/
put models/weights.bin /data/PS4NeuralEngine/model/

# Update plugins.ini
put - <<'EOF' /data/GoldHEN/plugins.ini
[default]
ps4_neural_engine.prx
EOF
```

### Opção D: PKG Installer (USB)
1. Copy `build/ps4_neural_engine_latest.pkg` to USB
2. **Settings → Debug → Game → Package Installer**
3. Install → **Settings → GoldHEN → Restart GoldHEN**

---

### 📁 PS4 Directory Structure (Auto-managed)

```
/data/
├── pkg/
│   ├── ps4_neural_engine_20261129_143000.pkg   ← Current
│   └── old/                                    ← Auto-rotated here
│       ├── ps4_neural_engine_20261128_101500.pkg
│       └── ps4_neural_engine_20261127_090000.pkg
├── GoldHEN/
│   ├── plugins/
│   │   └── ps4_neural_engine.prx
│   └── plugins.ini
└── PS4NeuralEngine/
    ├── model/
    │   ├── manifest.json
    │   └── weights.bin
    ├── shaders/
    │   └── *.sb (9 files)
    └── captures/
        ├── frametimes.csv
        └── frame_*.bmp
```

---

## 🎮 Controller Chords

| Buttons | Action |
|---------|--------|
| **L3 + L1 + △** | Toggle Neural Engine ON/OFF |
| **L3 + L1 + ○** | Toggle Telemetry (CSV + BMP capture) |
| **L3 + L1 + ×** | Show Stats (FPS, VRAM, Latency) |
| **L3 + R3 + L1 + R1 + □** | Stop Plugin |

### Notifications
```
[PNE] Plugin loaded - L3+L1+Triangle to enable neural
[PNE] Neural engine ENABLED
[PNE] Frames: 1234, Avg: 5.23ms, VRAM: 1024MB
[PNE] Telemetry STARTED
```

---

## 📊 Telemetry

Generated in `/data/PS4NeuralEngine/captures/`:
```
frametimes.csv    # frame, fps, neural_ms, vram_mb, title_id
frame_000001.bmp  # captured frames (when recording)
```

### GitHub Upload (OAuth Device Flow)
1. **L3+L1+○** → Starts device flow, shows URL + code
2. Open URL on PC/phone, enter code
3. **L3+L1+×** → Preview → Confirm upload
4. Files → `demolidorreddragons/NR/captures/`

---

## ⚙️ Configuration

`/data/PS4NeuralEngine/config.json`:
```json
{
  "neural": {
    "enabled": true,
    "quality_mode": "balanced",
    "target_fps": 60
  },
  "capture": {
    "enabled": false,
    "path": "/data/PS4NeuralEngine/captures",
    "max_frames": 1000
  },
  "adapters": {
    "auto_detect": true,
    "force_adapter": ""
  },
  "github": {
    "auto_upload": false,
    "repo": "demolidorreddragons/NR"
  }
}
```

### Quality Modes
| Mode | Resolution Scale | Target FPS | VRAM |
|------|-----------------|------------|------|
| Quality | 1.5x (720p→1080p) | 30 | ~1.8GB |
| Balanced | 1.7x (648p→1080p) | 60 | ~1.5GB |
| Performance | 2.0x (540p→1080p) | 60 | ~1.2GB |

---

## 🐛 Troubleshooting

| Symptom | Cause | Fix |
|---------|-------|-----|
| Plugin won't load | PRX signature/title ID wrong | Verify `create-fself --title-id=0x3800000000000011` |
| GPU Hang | Missing barrier between dispatches | Check `pne_compute_barrier` in neural_infer |
| OOM (VRAM) | Weights + intermediates > 2GB | Enable FP8 quantization, reduce max_intermediate |
| No motion vectors | Wrong adapter for game | Check `title_id`, force adapter in config |
| Crash on hook | GNM version mismatch | Generic adapter fallback |
| Shader compile fail | psbc target wrong | Use `--target=gfx804 --optimize=3` |
| Deploy fails | lftp not installed | `sudo apt install lftp` |
| PKG not in installer | Wrong path | PKG must be in `/data/pkg/` on PS4 |
| Old PKG not rotated | Manual FTP used | Use `./tools/deploy_pkg.sh` or `--deploy` |

### Logs
```bash
# Installer log
cat /data/GoldHEN/ps4_neural_engine_install.log

# Kernel log (GoldHEN TCP 12800 or UART)
[PNE] plugin_load
[PNE] Neural engine initialized successfully
[PNE] Neural thread started
```

### Target Metrics
| Metric | Target | Critical |
|--------|--------|----------|
| Neural latency | < 6ms | ✅ |
| VRAM overhead | < 1.5 GB | ✅ |
| Zero GPU hangs | 100% | ✅ |
| SSIM vs native | > 0.95 | ⚠️ |

---

## 📁 Project Structure

```
NR/
├── CMakeLists.txt                    # Host test build
├── README.md                         # This file
├── EXECUTION_PLAN.md                 # Development roadmap
├── BUILD_INSTRUCTIONS.md             # Detailed build guide
├── KNOWN_ISSUES.md                   # Known limitations
├── manifest.json                     # Model topology (user-provided)
├── models/
│   ├── manifest.json                 # Copied for PKG
│   └── weights.bin                   # Copied for PKG (147MB)
├── shaders/                          # GLSL compute shaders
│   ├── gemm_tiled_fp16.comp
│   ├── conv2d_im2col.comp
│   ├── pointwise_fused.comp
│   ├── layernorm.comp
│   ├── attention_fused.comp
│   ├── upsample_pixel_shuffle.comp
│   ├── fp8_quantize_dequantize.comp
│   ├── texture_to_buffer.comp        # Readback
│   └── buffer_to_texture.comp        # Upload
├── src/
│   ├── neural_inference.hpp/cpp      # Model loading, execution plan, inference
│   ├── compute_backend.hpp/cpp       # GNM compute: pipelines, buffers, sync
│   ├── framebuffer_capture.hpp/cpp   # Frame capture pipeline
│   ├── framebuffer_adapters.cpp      # Decima, UE4, Unity, Generic adapters
│   ├── telemetry.cpp                 # CSV/BMP capture, GitHub upload
│   ├── telemetry_bridge.cpp          # C exports for PRX
│   ├── neural_kernels.cpp            # Kernel registry
│   └── plugin_common.c               # PRX utilities
├── platform/ps4/goldhen/plugin/
│   ├── CMakeLists.txt                # PRX build + shader pipeline
│   ├── main_integrated.c             # PRX entry: hooks, threads, chords
│   ├── plugin_common.h/c             # GoldHEN plugin common
│   ├── telemetry_bridge.h            # Telemetry exports
│   └── github_client.cpp             # OAuth device flow
├── installer/                        # PKG installer (optional)
│   ├── main.c
│   └── CMakeLists.txt
└── tools/
    └── build_pkg.sh                  # PKG creation script
```

---

## 🔬 Technical Details

### Model: OpenDLSS-NR 310.8.3
- **Blocks**: 106 (71 weight layers + 35 attention/norm)
- **Tensors**: 153 (3 inputs, 1 output, 149 weights/intermediates)
- **Weights**: 147,689,898 bytes (FP16)
- **Max Intermediate**: 64 MB (ping-pong ×3 = 192 MB)
- **Ops**: Conv, Attention, LayerNorm, Linear, PixelShuffle, Pointwise, Pool

### Compute Shaders (9 kernels)
| Shader | Purpose | Workgroup |
|--------|---------|-----------|
| `gemm_tiled_fp16` | Tiled FP16 GEMM (conv im2col) | 16×16×1 |
| `conv2d_im2col` | Direct 3×3 conv via im2col | 16×16×1 |
| `pointwise_fused` | Add/Mul/ReLU/Sigmoid/GELU/SiLU | 256×1×1 |
| `layernorm` | LayerNorm (ViT blocks) | 256×1×1 |
| `attention_fused` | QKV + Scores + Output | 64×64×1 |
| `upsample_pixel_shuffle` | 2× Pixel Shuffle upscale | 16×16×1 |
| `fp8_quantize_dequantize` | FP8 E4M3 ↔ FP16 | 256×1×1 |
| `texture_to_buffer` | GPU texture → CPU buffer (readback) | 16×16×1 |
| `buffer_to_texture` | CPU buffer → GPU texture (upload) | 16×16×1 |

### Memory Layout
```
VRAM Allocation (approx):
├── Weights (persistent)     ~148 MB
├── Ping-pong ×3 (scratch)   ~192 MB
├── Frame I/O textures       ~50 MB
├── Descriptors/Pipelines    ~10 MB
└── Total                    ~400 MB (well under 2GB limit)
```

---

## 📜 License

| Component | License |
|-----------|---------|
| PRX/Installer Code | MIT |
| OpenDLSS-NR Reference | MIT (clshortfuse/OpenDLSS-NR) |
| DLSS 5 Weights | **NVIDIA Proprietary** — NOT INCLUDED |
| GoldHEN SDK | BSD-3 |

---

## 🙏 Credits

- **OpenDLSS-NR** — clshortfuse (reference implementation)
- **GoldHEN** — sirost, golden, etc.
- **OpenOrbis** — OpenOrbis team
- **RenoDX** — clshortfuse (DLSS 5 weights extraction)

---

## 📞 Support

- **Issues**: GitHub Issues at `demolidorreddragons/NR`
- **Logs Required**: `frametimes.csv` + `install.log` + `klog`
- **Hardware**: PS4 Pro 14.02 + GoldHEN 2.4b18.14 (others untested)

---

*Built for PS4 Pro • Powered by GCN 4.0 • Neural upscaling at 60fps*