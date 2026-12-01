# PS4 Neural Engine - Execution Plan (Offline-First)

## Status Atual (28/11/2026)

### ✅ Concluído
- [x] Pesos DLSS-NR 310.8.3 parseados (153 tensores, 71 blocos, 147MB)
- [x] `manifest.json` completo gerado com estrutura `PneModelManifest`
- [x] Arquivos copiados para `models/` (weights + manifest)
- [x] Headers principais: `neural_inference.hpp`, `compute_backend.hpp`, `framebuffer_capture.hpp`, `telemetry.hpp`
- [x] Implementações: `neural_inference.cpp`, `compute_backend.cpp`, `framebuffer_capture.cpp`, `framebuffer_adapters.cpp`, `telemetry.cpp`
- [x] Shaders GLSL (7 kernels validados: GEMM, Conv2D, Pointwise, LayerNorm, Attention, Upsample, FP8)
- [x] CMakeLists.txt para PRX com pipeline shader (GLSL → SPIR-V → .sb via PSBC)
- [x] `main_integrated.c` - entry point PRX com hooks GNM, threads neural/input
- [x] Adapters: Generic, Decima, Unreal, Unity

### ⏳ Pendente (Ordem de Execução)

---

## FASE 0: Validação Local (Sem PS4) - **Esta Semana**

### Tarefa 0.1: Compilar Host Tools (Windows/Linux)
```bash
# Verificar toolchain OpenOrbis
ls /opt/openorbis/bin/  # ou $OPENORBIS
# Deve ter: clang, lld, create-fself, psbc, glslangValidator
```

**Critério**: `clang --version` mostra target `x86_64-scei-ps4`

### Tarefa 0.2: Build System Test (CMake Configure Only)
```bash
mkdir build && cd build
cmake -DCMAKE_TOOLCHAIN_FILE=/opt/openorbis/toolchain.cmake \
      -DGOLDHEN_PLUGIN_SDK=/path/to/goldhen-plugin-sdk \
      ../platform/ps4/goldhen/plugin
```
**Critério**: Configure succeeds, finds all tools

### Tarefa 0.3: Shader Compilation Pipeline Test
```bash
# Test single shader
/opt/openorbis/bin/glslangValidator -V --target-env vulkan1.1 \
  -o test.spv ../../../../shaders/gemm_tiled_fp16.comp
/opt/openorbis/bin/psbc -i test.spv -o test.sb --target=gfx804 --optimize=3
```
**Critério**: Gera `.sb` válido (verificar com `psbc --info test.sb`)

### Tarefa 0.4: Compilar PRX (Host Build Only)
```bash
cmake --build build --target ps4_neural_engine_prx -j4
```
**Critério**: Gera `ps4_neural_engine.prx` assinado (~2-5MB)

### Tarefa 0.5: Verificar Manifest Loading (Unit Test Host)
```c
// test_manifest_load.c - compilar com clang host
#include "neural_inference.hpp"
int main() {
    PneModelManifest* m = nullptr;
    bool ok = pne_manifest_load_json("../models/manifest.json", &m);
    assert(ok && m->tensor_count == 157 && m->block_count == 106);
    printf("OK: %u tensors, %u blocks, %.1fMB weights\n",
           m->tensor_count, m->block_count, m->total_weights_size/1024.0/1024.0);
    pne_manifest_free(m);
}
```
**Critério**: Load succeeds, contagem correta

---

## FASE 1: Deploy & Smoke Test no PS4 Pro (FW 14.02)

### Tarefa 1.1: Preparar PS4 via FTP
```bash
# FTP 192.168.0.17:2121
# Criar estrutura:
/data/PS4NeuralEngine/
├── model/
│   ├── manifest.json
│   └── weights.bin (WEIGHTS_HT_1033.bin)
├── shaders/
│   ├── gemm_tiled_fp16.sb
│   ├── conv2d_im2col.sb
│   ├── pointwise_fused.sb
│   ├── layernorm.sb
│   ├── attention_fused.sb
│   ├── upsample_pixel_shuffle.sb
│   └── fp8_quantize_dequantize.sb
└── plugins/
    └── ps4_neural_engine.prx
```

### Tarefa 1.2: Carregar PRX via GoldHEN
- GoldHEN 2.4b18.14 → Plugins → Load Plugin
- Selecionar `ps4_neural_engine.prx`

### Tarefa 1.3: Verificar Logs Iniciais
```
[PNE] plugin_load
[PNE] Initializing neural engine...
[PNE] Neural engine initialized successfully
[PNE] Plugin loaded - L3+L1+Triangle to enable neural
```
**Critério**: Sem kernel panic, plugin carrega

### Tarefa 1.4: Teste Chord L3+L1+Triangle (Enable)
- Deve aparecer: `[PNE] Neural engine ENABLED`
- Verificar se `g_neural_enabled` = true

### Tarefa 1.5: Teste Captura Framebuffer (Sem Neural)
- Chord L3+L1+Circle (Telemetry START)
- Jogar 30s
- Chord L3+L1+Circle (Telemetry STOP)
- Verificar `/data/PS4NeuralEngine/captures/events.csv` tem dados

---

## FASE 2: Neural Inference Pipeline (O Core)

### Tarefa 2.1: Carregar Pesos + Validar SHA-256
```c
// No initialize_neural_engine():
if (!pne_weights_validate(g_weights_ptr, g_weights_size, g_manifest)) {
    // Log erro com hash esperado vs actual
}
```
**Critério**: SHA-256 match, bounds check pass

### Tarefa 2.2: Build Execution Plan
- `pne_neural_build_plan()` deve popular `exec_steps` com 106 passos
- Cada step tem pipeline válido (não null)
- Dispatch dimensions calculadas

### Tarefa 2.3: Bind Input Tensors (Frame Real)
- `pne_neural_bind_input("input_color", ...)` com textura do capture
- `pne_neural_bind_input("input_motion_vectors", ...)`
- `pne_neural_bind_input("input_depth", ...)`

### Tarefa 2.4: Primeira Inferência (1 Frame)
```c
bool success = pne_neural_infer(g_neural_ctx, cmd_ctx, &input, &output);
// Verificar:
// - success == true
// - gpu_cycles > 0
// - output_color tem dados válidos (não NaN/inf)
```

### Tarefa 2.5: Medir Latência
- Target: < 16.6ms (60fps) ou < 33ms (30fps)
- Log: `[PNE] Frame %llu: neural=%.2fms, VRAM=%lluMB`

---

## FASE 3: Otimização & Qualidade

### Tarefa 3.1: Persistent VRAM Resources
- Substituir upload por-frame por buffers persistentes
- Ping-pong buffers para intermediários (já implementado)

### Tarefa 3.2: Async Compute Queue
- Verificar `g_compute_ctx->compute_queue` separado da graphics queue
- Fences entre capture → compute → present

### Tarefa 3.3: FP8 Quantization (Opcional)
- Ativar `pne_kernel_fp8_quantize/dequantize` se VRAM apertado
- Validar qualidade visual vs FP16

### Tarefa 3.4: Per-Title Adapter Tuning
- Testar em: God of War (Decima), Ghost of Tsushima, Days Gone (UE4), etc.
- Ajustar `mv_scale_factor`, `depth_params` por engine

---

## FASE 4: Polish & Release

### Tarefa 4.1: UI/UX
- Notificações claras (enabled/disabled/stats)
- Overlay opcional com FPS/latency

### Tarefa 4.2: Telemetry Export
- CSV → análise offline (Python/Excel)
- Gráficos: frame time, neural time, VRAM usage

### Tarefa 4.3: Documentação Final
- `README.md` com instalação, chords, troubleshooting
- `KNOWN_ISSUES.md`

### Tarefa 4.4: Build Release PKG
```bash
cmake --build build --target package
# Gera pkg_root/ para orbis-pub-gen
```

---

## Estratégia Anti-Rate-Limit (Para Nós)

| Atividade | Como Fazer Offline |
|-----------|-------------------|
| Compilar | `cmake --build` local |
| Testar shaders | `psbc` local |
| Validar manifest | Unit test C compilado host |
| Debug neural | Logs no PS4 via FTP/USB |
| Pesquisar docs | Offline: GNM docs, GoldHEN SDK headers |

**Regra**: Zero chamadas web durante build/test. Só FTP para deploy.

---

## Próxima Ação Imediata (Agora)

1. **Verificar toolchain OpenOrbis instalado**
2. **Rodar Tarefa 0.2 (CMake configure)**
3. **Se OK → Tarefa 0.3 (Shader compile test)**
4. **Se OK → Tarefa 0.4 (Build PRX)**

Quer que eu execute a Tarefa 0.2 agora? (Preciso do path do OpenOrbis e GoldHEN SDK)