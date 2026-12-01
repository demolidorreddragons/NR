# Plano Técnico Completo — PS4 Neural Engine (DLSS-like no PS4 Pro 14.02 + GoldHEN)

> **Base:** Repositório `demolidorreddragons/NR` — scaffold diagnóstico GoldHEN
> **Objetivo:** Neural upscaling em tempo real (estilo DLSS 3/4) no PS4 Pro (GCN 4.0, 4.2 TFLOPS FP16)
> **Modelo:** OpenDLSS-NR 310.8.3 — 71 blocos, 153 tensores, validado byte-level (audit `DLSSNR_310_8_3_LAYOUT_AUDIT.md`)
> **Compute Shaders:** 5 kernels GLSL → SPIR-V → `.sb` (GCN8) validados host-side (`GCN8_GFX8_ARTIFACT_44739871394.md`)

---

## 📊 GAP ANALYSIS — O que Existe vs. O que Faltam

| Camada | Existe | Falta (Crítico) |
|--------|--------|-----------------|
| **Hook GNM** | `sceGnmSubmitAndFlipCommandBuffers` timestamp | Interceptação framebuffer **segura** (GPU readback, cache coherency, validation) |
| **Telemetria** | CSV frametimes + BMP dump (title-specific adapters) | Pipeline tempo real — zero overhead no hot path |
| **PRX GoldHEN** | Controller chords, OAuth device flow, upload scaffold | **Conflito identidade PRX** (4 SHA-256 distintos), load no 14.02 não validado |
| **PKG Installer** | Copia PRX, atualiza `plugins.ini`, log | Patch delta-only validado PC-only, **hardware test gate fechado** |
| **Neural Inference** | **ZERO** — nem loader, nem runtime, nem kernels | ONNX→GCN compiler, FP16/INT8 quantization, memory manager, dispatcher |
| **GNM Compute Backend** | **ZERO** | Async compute queue, descriptor sets, barriers/fences, RW descriptors |
| **Temporal Reconstruction** | **ZERO** | History buffer (N frames), motion vectors, depth, exposure, jitter, anti-ghosting |
| **Title Integration** | Adapters só p/ dump BMP | Universal render path + per-game adapter (injection points, resource binding) |
| **Model Weights/REA** | Arquivos existem (você tem) | Pipeline carregamento: `.bin` → VRAM, descriptor binding, constant buffers |

---

## 🏗️ ARQUITETURA ALVO (Runtime)

```
┌─────────────────────────────────────────────────────────────────────┐
│                         GAME PROCESS                                │
│  ┌──────────────┐    ┌──────────────┐    ┌──────────────┐          │
│  │  Render Low  │───▶│  GNM Submit  │───▶│   Present    │          │
│  │  Res + MV    │    │  & Flip      │    │              │          │
│  │  + Depth     │    └──────┬───────┘    └──────┬───────┘          │
│  └──────────────┘           │                   │                  │
│                             ▼                   ▼                  │
│                    ┌──────────────────────────────────┐           │
│                    │      PNE HOOK (PRX)              │           │
│                    │  1. Intercept GNM submit         │           │
│                    │  2. Extract MV/Depth/Color       │           │
│                    │  3. Queue async compute work     │           │
│                    └──────────────┬───────────────────┘           │
│                                   │                               │
│                    ┌──────────────▼───────────────────┐           │
│                    │   GCN8 COMPUTE QUEUE (Async)     │           │
│                    │  ┌────────────────────────────┐  │           │
│                    │  │  Neural Upscale Kernel     │  │           │
│                    │  │  - Input: Color+MV+Depth   │  │           │
│                    │  │  - Weights: 71 blocks      │  │           │
│                    │  │  - Output: High-res frame  │  │           │
│                    │  └────────────────────────────┘  │           │
│                    │  ┌────────────────────────────┐  │           │
│                    │  │  Temporal Reconstruct      │  │           │
│                    │  │  - History buffer (4-8)    │  │           │
│                    │  │  - Motion compensation     │  │           │
│                    │  │  - Anti-ghosting           │  │           │
│                    │  └────────────────────────────┘  │           │
│                    └──────────────────────────────────┘           │
└─────────────────────────────────────────────────────────────────────┘
```

---

## 📦 FASE 0 — FUNDAÇÃO & DEPLOY (Bloqueio Atual)
**Duração:** 1-2 semanas | **Pré-requisito para TODAS as outras**

### 0.1 Resolver Conflito Identidade PRX (CRÍTICO)
- [ ] Auditar os 4 hashes: ativo (`1481214d...`), FTP LIST (224KB), FTP GET (296KB), manifest (`54e85951...`), PKG (`1e453171...`)
- [ ] Identificar qual é o **build correto** (comparar com `git_ver.h` + artifact CI)
- [ ] Fixar build pipeline → single source of truth
- [ ] Validar `create-fself` assinatura + title ID `0x3800000000000011`

### 0.2 Validar Load no FW 14.02 + GoldHEN 2.4b18.14
- [ ] Deploy via PKG installer (não substitui app existente PNEU00001 01.10)
- [ ] Verificar `plugins.ini` entry `[default]` → `ps4_neural_engine.prx`
- [ ] Log de load: `klog("[PNE] module_start")` visível no debug
- [ ] Controller chords respondendo (L3+L1+Triangle = toggle capture)

### 0.3 Estabilizar Pipeline CI/CD
- [ ] Windows self-hosted runner (`ps4-lan`) operacional
- [ ] Workflow `ps4-control-plane-preflight.yml` read-only passing
- [ ] Staging workflow version-pinned + QA evidence
- [ ] Artefatos: PRX (`.prx`), PKG (`.pkg`), Model (`.zip`), Shaders (`.sb`)

**Critério de Saída Fase 0:** PRX carrega no console, chords funcionam, zero crashes, telemetria CSV gera `frametimes.csv` válido.

---

## 📦 FASE 1 — FRAMEBUFFER CAPTURE SEGURO
**Duração:** 2-4 semanas | **Base para inferência**

### 1.1 GNM Resource Interception
- [ ] Hook `sceGnmSubmitCommandBuffers` + `sceGnmSubmitAndFlipCommandBuffers`
- [ ] Extrair `Gnm::GfxCmdBuffer` → identificar render targets ativos
- [ ] Detectar: color (RGBA8/16), depth (D32_FLOAT), motion vectors (RG16_FLOAT)

### 1.2 GPU Readback Pipeline
```cpp
// Pseudo-API target
struct FrameResources {
    Gnm::Texture* color_rt;      // Low-res color
    Gnm::Texture* depth_rt;      // Depth buffer
    Gnm::Texture* mv_rt;         // Motion vectors
    Gnm::GfxCmdBuffer* cmd_buf;  // Para barriers
    uint32_t frame_index;
};

bool capture_frame_resources(const FrameResources& res, StagingBuffer* out);
```

- [ ] Criar staging buffers (CPU-readable, `Gnm::kDataFormatR8G8B8A8Unorm`)
- [ ] `sceGnmCopyImage` / `sceGnmBlit` → staging com cache flush
- [ ] `sceGnmWaitOnAddress` / fences para sincronização
- [ ] Validar: pitch alignment, tile mode, DCC/DELTA decompression

### 1.3 Title-Specific Adapters → Universal Adapter
- [ ] Mapear pontos de injeção por engine (Unity, Unreal, Decima, custom)
- [ ] Heurística: detectar render pass principal via hash de shader / render target size
- [ ] Fallback: captura full-frame se MV/Depth indisponíveis (modo compatibilidade)

**Critério de Saída Fase 1:** Captura estável 1080p→540p color + MV + depth @ 60fps sem stall no jogo, BMP dump válido.

---

## 📦 FASE 2 — GNM COMPUTE BACKEND (Async Compute)
**Duração:** 3-6 semanas | **Motor de execução neural**

### 2.1 Compute Pipeline Infrastructure
- [ ] `Gnm::ComputePipeline` creation from `.sb` binaries
- [ ] Descriptor sets: SRV (input textures), UAV (output), CBV (constants)
- [ ] Root signature / pipeline layout matching GLSL `layout(set=0, binding=X)`
- [ ] Async compute queue: `sceGnmSubmitCommandBuffers` com `GNM_QUEUE_TYPE_COMPUTE`

### 2.2 Memory Management
```cpp
struct NeuralResources {
    // Persistent (alloc once)
    Gnm::Buffer weight_buffers[71];     // Model weights VRAM
    Gnm::Buffer constant_buffer;        // Frame params
    Gnm::Texture history_buffer[8];     // Temporal history
    
    // Per-frame (ring buffer)
    Gnm::Texture input_color[3];        // Triple buffer
    Gnm::Texture input_depth[3];
    Gnm::Texture input_mv[3];
    Gnm::Texture output_frame[3];
};
```
- [ ] `Gnm::allocateMemory` com `GNM_HEAP_TYPE_GPU_ONLY` (weights) + `GNM_HEAP_TYPE_CPU_GPU` (staging)
- [ ] Sub-allocation para weights (packed layout do manifest)
- [ ] Descriptor table updates per-frame (double/triple buffered)

### 2.3 Synchronization & Barriers
- [ ] `Gnm::Barrier` transitions: `SHADER_RESOURCE` ↔ `UNORDERED_ACCESS` ↔ `RENDER_TARGET`
- [ ] Fence entre graphics queue (game) e compute queue (PNE)
- [ ] `sceGnmWaitOnAddress` / `sceGnmWriteImmediate` para sinalização

### 2.4 Shader Validation (já tem base)
- [ ] 5 kernels `.sb` validados host-side → testar dispatch real no console
- [ ] Métricas alvo: < 2ms/frame compute @ 540p→1080p (36 CUs, 2.1GHz)
- [ ] VGPR/SGPR/LDS usage dentro limits (16 VGPR, 32 SGPR, 2KB LDS confirmado)

**Critério de Saída Fase 2:** Dispatch compute shader real no console, output texture válida, sem GPU hang, < 3ms overhead.

---

## 📦 FASE 3 — NEURAL INFERENCE ENGINE
**Duração:** 4-8 semanas | **Coração do DLSS**

### 3.1 Model Loader (OpenDLSS-NR 310.8.3)
```cpp
// Manifest-driven loading
struct ModelManifest {
    uint32_t block_count;           // 71
    uint32_t tensor_count;          // 153
    TensorRecord tensors[153];      // name, offset, size, dtype, shape
    BlockGraph blocks[71];          // op_type, inputs[], outputs[], attrs
};
```
- [ ] Parser `manifest.json` + `weights.bin` (packed stage 147MB)
- [ ] Validar SHA-256 `36c005a3...` contra audit
- [ ] Carregar para `weight_buffers` VRAM (packed layout, zero-copy)

### 3.2 Operator Implementation (GCN8 ISA)
| Operador | Count | Status | Implementação |
|----------|-------|--------|---------------|
| Conv2D / Depthwise | ~40 | ❌ | Winograd / Im2col + GEMM |
| Pointwise (Add, Mul, ReLU) | ~30 | ❌ | Fused element-wise kernels |
| Concat / Split | ~10 | ❌ | Buffer offset math |
| Upsample (bilinear/nearest) | ~5 | ❌ | Texture sampler + compute |
| LayerNorm / GroupNorm | ~8 | ❌ | Parallel reduction |
| Attention (ViT blocks 31-38) | 8 | ❌ | FlashAttention-style tiling |

- [ ] **Prioridade:** Convs + Pointwise (80% do grafo)
- [ ] Kernel fusion: Conv+Bias+ReLU em single dispatch
- [ ] FP16 accumulate (já validado em `GCN8_GFX8_ARTIFACT`)

### 3.3 Quantization & Optimization
- [ ] FP32→FP16 weights (metade VRAM, 2x throughput)
- [ ] INT8 quantization (se acurácia aceitável) — `E4M3` encode/decode validado
- [ ] Weight pruning / distillation se > 4ms/frame
- [ ] Constant folding + dead code elimination no grafo

### 3.4 Execution Scheduler
```cpp
class NeuralScheduler {
    // Topological sort do block graph
    // Resource-aware: VGPR pressure, LDS, bandwidth
    // Double-buffered dispatch para overlapping
    void record_compute_commands(Gnm::GfxCmdBuffer* cb, uint32_t frame_idx);
};
```
- [ ] Graph compilation → dispatch sequence
- [ ] Ping-pong buffers para intermediate tensors
- [ ] Profile-guided scheduling (NSight / GPU Profiler)

**Critério de Saída Fase 3:** Inferência completa 71 blocos @ 540p→1080p < 4ms, output numericamente equivalente a referência (CPU fallback), sem OOM.

---

## 📦 FASE 4 — TEMPORAL RECONSTRUCTION (DLSS 3/4 Core)
**Duração:** 3-5 semanas | **Qualidade visual**

### 4.1 History Buffer Management
- [ ] Circular buffer 8 frames: color (RGBA16F) + depth (R32F) + MV (RG16F)
- [ ] Jitter pattern: halton sequence / blue noise (offset sub-pixel)
- [ ] Exposure compensation (auto-exposure do jogo ou manual)

### 4.2 Motion Vector Processing
- [ ] Decode MV buffer (formato game-specific: RG16F normalized / pixel)
- [ ] Velocity clamping + outlier rejection
- [ ] Disocclusion detection via depth comparison

### 4.3 Temporal Accumulation Kernel
```glsl
// Compute shader: temporal_reconstruct.comp
layout(local_size_x = 16, local_size_y = 16) in;
layout(set=0, binding=0) uniform sampler2D history[8];
layout(set=0, binding=8) uniform sampler2D current_color;
layout(set=0, binding=9) uniform sampler2D current_depth;
layout(set=0, binding=10) uniform sampler2D motion_vectors;
layout(set=0, binding=11) uniform sampler2D output_high_res;

void main() {
    // 1. Reproject history via MV
    // 2. Depth-based occlusion test
    // 3. Variance-clipped accumulation (YCoCg)
    // 4. Anti-ghosting: neighbor clamping
    // 5. Sharpening (CAS / FidelityFX)
}
```
- [ ] Reprojection bilinear + depth-aware
- [ ] Variance clipping (KNN / moment-based)
- [ ] Anti-flicker: temporal stability weight
- [ ] CAS (Contrast Adaptive Sharpening) pass final

### 4.4 Integration com Neural Upscale
- [ ] Pipeline: Low-res → Neural Upscale → Temporal Reconstruct → Output
- [ ] Ou: Neural Upscale **já inclui** temporal (como DLSS 3) — decidir arquitetura
- [ ] History feed: neural output → history buffer (não low-res)

**Critério de Saída Fase 4:** Ghosting < 5% pixels, flicker < 2%, sharpness > referência nativa 1080p, estabilidade temporal subjetiva.

---

## 📦 FASE 5 — TITLE INTEGRATION & POLISH
**Duração:** Contínuo (começa na Fase 1) | **Usabilidade real**

### 5.1 Universal Adapter Framework
```cpp
struct TitleAdapter {
    const char* title_id_pattern;     // "CUSAXXXXX"
    const char* engine_signature;     // Shader hash / module name
    
    // Detection
    bool (*detect)(Gnm::GfxCmdBuffer*);
    
    // Resource binding
    FrameResources (*extract)(Gnm::GfxCmdBuffer*);
    
    // Optional: custom jitter, MV scale, depth decode
    float mv_scale;
    DepthFormat depth_fmt;
};
```
- [ ] Registry dinâmico (carregado de `/data/PS4NeuralEngine/adapters/`)
- [ ] Fallback genérico: captura full-frame, sem MV/Depth (modo "FSR-like")

### 5.2 Per-Game Profiles (Prioridade)
| Jogo | Engine | MV/Depth | Status |
|------|--------|----------|--------|
| Bloodborne | Custom | ❌ | Fallback only |
| Ghost of Tsushima | Decima | ✅ | Alta prioridade |
| God of War | Decima | ✅ | Alta prioridade |
| Spider-Man | Custom | ✅ | Média |
| Elden Ring | Custom | Parcial | Média |
| Cyberpunk 2077 | REDengine | ✅ | Baixa (pesado) |

### 5.3 UI/UX no Console
- [ ] Overlay GoldHEN: toggle ON/OFF, mode (Quality/Balanced/Performance)
- [ ] Metrics HUD: frametime, GPU %, VRAM, neural latency
- [ ] Config persistente: `/data/PS4NeuralEngine/config.json`

### 5.4 Privacy & Upload (já scaffolded)
- [ ] Two-press confirmation (preview → confirm) implementado
- [ ] TLS validation enforced
- [ ] Token memory-only, zeroed after use

---

## 📦 FASE 6 — VALIDAÇÃO HARDWARE & RELEASE
**Duração:** 2-4 semanas | **Definition of Done**

### 6.1 Test Matrix
| Config | Jogos Testados | Métricas |
|--------|----------------|----------|
| PS4 Pro 14.02 + GoldHEN 2.4b18.14 | 10+ | FPS, frametime, qualidade, estabilidade |
| PS4 Base (se suportado) | 5+ | Degradation graceful |
| Diferentes TVs/monitores | 3+ | Latência, overscan |

### 6.2 Performance Targets
| Métrica | Target | Crítico |
|---------|--------|---------|
| Neural + Temporal latency | < 6ms (16.6ms @ 60fps) | ✅ |
| VRAM overhead | < 1.5 GB | ✅ |
| Bandwidth | < 50 GB/s | ✅ |
| Zero GPU hangs | 100% | ✅ |
| Zero crashes | 100% | ✅ |
| Quality vs Native 1080p | SSIM > 0.95, PSNR > 35dB | ⚠️ |

### 6.3 Packaging Final
- [ ] PKG base + patch delta pipeline automatizado
- [ ] PRX assinado, versionado, SHA-256 documentado
- [ ] Changelog, known issues, compatibility list
- [ ] Fonte aberta (exceto pesos se licenciados)

---

## 🔧 DEPENDÊNCIAS TÉCNICAS & RISCOS

| Risco | Probabilidade | Impacto | Mitigação |
|-------|---------------|---------|-----------|
| GCN8 sem Tensor Cores → inferência lenta | Alta | Crítico | FP16/INT8 aggressivo, kernel fusion, model pruning |
| VRAM 8GB compartilhada → OOM | Alta | Crítico | Streaming weights, compressed formats, history buffer pooling |
| Game GNM versions incompatíveis | Média | Alto | Adapter framework robusto, fallback FSR-like |
| GoldHEN 14.02 breaking changes | Baixa | Crítico | Test matrix, version pinning |
| Motion vector formats proprietários | Alta | Médio | Heurística + per-game adapter |
| REA/weights licensing | Desconhecida | Legal | Verificar licença OpenDLSS-NR / NVIDIA |

---

## 📋 CHECKLIST EXECUÇÃO (Por Fase)

### Fase 0 — Esta Semana
- [ ] Clonar repo local
- [ ] Build PRX local → comparar hash com os 4 conhecidos
- [ ] Identificar build correto → fixar pipeline
- [ ] Deploy PKG 015 no console → validar load
- [ ] Confirmar chords funcionando

### Fase 1 — Próximas 2-4 Semanas
- [ ] Implementar `capture_frame_resources()` 
- [ ] Testar com 3+ jogos (dump BMP → validar MV/Depth)
- [ ] Universal adapter v1

### Fase 2 — Paralelo com Fase 1
- [ ] Compute pipeline infrastructure
- [ ] Dispatch kernels `.sb` existentes no console
- [ ] Medir latency real

### Fase 3 — Core (Longa)
- [ ] Model loader (manifest + weights)
- [ ] Operadores prioritários (Conv, Pointwise, Norm)
- [ ] Scheduler + fusion
- [ ] Validação numérica vs CPU

### Fase 4 — Qualidade
- [ ] Temporal reconstruct kernel
- [ ] History buffer management
- [ ] CAS sharpening

### Fase 5 — Polish
- [ ] Per-game adapters (top 10 jogos)
- [ ] Overlay UI + config
- [ ] Stress test 48h

### Fase 6 — Release
- [ ] Test matrix completo
- [ ] PKG final + documentação
- [ ] Release GitHub + artifacts

---

## 🎯 PRÓXIMO PASSO IMEDIATO

**Você decide:** Qual fase atacar **agora**?

1. **Fase 0** — Resolver conflito PRX + validar load no console (precisa acesso físico ao PS4 Pro 14.02)
2. **Fase 1** — Framebuffer capture (posso codar local, testar depois)
3. **Fase 2** — Compute backend (posso codar shaders/host code local)
4. **Fase 3** — Neural inference engine (precisa dos pesos/REA seus + spec da arquitetura)

---

## 📝 O QUE PRECISO DE VOCÊ PARA AVANÇAR

| Item | Necessário? | Detalhes |
|------|-------------|----------|
| Acesso PS4 Pro 14.02 + GoldHEN | **SIM** (Fase 0, 6) | Para deploy/teste real |
| Pesos do modelo (`.bin`/`.onnx`) | **SIM** (Fase 3) | Formato, quantização, shapes |
| REA (Runtime Execution Artifacts) | **SIM** (Fase 3) | O que exatamente? Shader bytecode? Kernels compilados? |
| Manifest.json do modelo | **SIM** (Fase 3) | Do audit `DLSSNR_310_8.3` |
| Lista de jogos alvo prioritários | **SIM** (Fase 5) | Top 5-10 para adapters |
| Licença dos pesos | **SIM** (Release) | OpenDLSS-NR é MIT? NVIDIA? |

---

**Pronto para começar.** Me diga:
1. Qual fase prioridade **hoje**?
2. Tem o PS4 Pro acessível **agora** para Fase 0?
3. Pode compartilhar os pesos/REA/manifest (mesmo que só estrutura)?
4. Quer que eu comece codando **local** (Fase 1-3) enquanto você resolve Fase 0 no hardware?

---

*Documento vivo — atualizar conforme decisões e descobertas.*