# Build Instructions — PS4 Neural Engine (DLSS-like on PS4 Pro)

## 📋 Visão Geral

Este documento descreve como compilar e deployar o PS4 Neural Engine no PS4 Pro 14.02 + GoldHEN.

---

## 🛠️ Pré-requisitos

### Host (PC Windows/Linux)
- **OpenOrbis SDK v0.5.4** (pinned)
- **GoldHEN Plugins SDK** commit `bcea3c7`
- **Clang/LLD** com suporte a `x86_64-pc-freebsd`
- **CMake 3.20+**
- **Python 3** (para scripts de validação)
- **Git**

### Target (PS4 Pro)
- **FW 14.02**
- **GoldHEN 2.4b18.14+**
- **Acesso FTP** (porta 2121)
- **~200MB livres** em `/data/`

---

## 📦 Estrutura de Build

```
NR/
├── CMakeLists.txt                 # Host tests (telemetry)
├── platform/ps4/goldhen/plugin/
│   ├── Makefile                   # PRX build (original)
│   ├── main_integrated.c          # PRX integrado (NOVO)
│   ├── framebuffer_capture.hpp/cpp
│   ├── compute_backend.hpp/cpp
│   ├── neural_inference.hpp/cpp
│   └── ...outros fontes
├── installer/
│   └── main.c                     # PKG installer
├── src/
│   ├── telemetry.cpp
│   ├── telemetry_bridge.cpp
│   ├── framebuffer_capture.hpp/cpp
│   ├── framebuffer_adapters.cpp
│   ├── compute_backend.hpp/cpp
│   └── neural_inference.hpp/cpp
└── tools/
    └── build_pkg.sh
```

---

## 🔨 Build do PRX (PS4)

### 1. Preparar toolchain OpenOrbis

```bash
# Clone OpenOrbis v0.5.4
git clone --branch v0.5.4 https://github.com/OpenOrbis/OpenOrbis.git /opt/openorbis
source /opt/openorbis/environment.sh

# GoldHEN Plugins SDK
git clone https://github.com/GoldHEN/GoldHEN_Plugins_SDK.git /opt/gh_plugins
cd /opt/gh_plugins && git checkout bcea3c7
```

### 2. Compilar PRX

```bash
cd platform/ps4/goldhen/plugin

# Opção A: Makefile original (para compatibilidade)
make clean && make

# Opção B: CMake (recomendado para novo código)
mkdir build && cd build
cmake -DCMAKE_TOOLCHAIN_FILE=/opt/openorbis/toolchain.cmake ..
make -j$(nproc)
```

**Artefato gerado:** `ps4_neural_engine.prx` (assinado via `create-fself`)

### 3. Verificar PRX

```bash
# Verificar assinatura
elf-info ps4_neural_engine.prx

# SHA-256
sha256sum ps4_neural_engine.prx
```

---

## 📦 Build do PKG Installer

```bash
cd installer
# Compilar com OpenOrbis
mkdir build && cd build
cmake -DCMAKE_TOOLCHAIN_FILE=/opt/openorbis/toolchain.cmake ..
make

# Gerar PKG (requer tools/build_pkg.sh)
cd ../..
./tools/build_pkg.sh
```

**Artefato gerado:** `ps4_neural_engine_installer.pkg`

---

## 🧠 Arquivos de Modelo (OBRIGATÓRIOS)

**Você DEVE fornecer estes arquivos em `/data/PS4NeuralEngine/model/` no PS4:**

| Arquivo | Descrição | Fonte |
|---------|-----------|-------|
| `manifest.json` | Descreve 71 blocos, 153 tensores, topologia | Seu modelo DLSS 5 |
| `weights.bin` | Blob packed 147MB (SHA `36c005a3...`) | Seus pesos |

### Formato `manifest.json` (exemplo)

```json
{
  "version_major": 310,
  "version_minor": 8,
  "version_patch": 3,
  "model_name": "DLSS-NR",
  "source_commit": "9d08f41",
  "weights_sha256": ["0x36c005a3...", "..."],
  "total_weights_size": 147683778,
  "max_intermediate_size": 52428800,
  "tensors": [
    {
      "name": "input_color",
      "offset": 0,
      "size": 1048576,
      "dtype": "float16",
      "layout": "nchw",
      "shape": [1, 3, 540, 960],
      "block_id": 0,
      "is_input": true,
      "is_weight": false
    },
    {
      "name": "block0_conv_weight",
      "offset": 1048576,
      "size": 2097152,
      "dtype": "float16",
      "layout": "oihw",
      "shape": [64, 3, 3, 3],
      "block_id": 0,
      "is_weight": true
    }
    // ... 151 tensores mais
  ],
  "blocks": [
    {
      "name": "block0_conv",
      "op_type": "Conv",
      "block_id": 0,
      "inputs": ["input_color", "block0_conv_weight"],
      "outputs": ["block0_output"],
      "attrs": [
        {"key": "stride", "value": [1, 1]},
        {"key": "padding", "value": [1, 1]},
        {"key": "groups", "value": 1}
      ]
    }
    // ... 70 blocos mais
  ],
  "topo_order": [0, 1, 2, ..., 70]
}
```

---

## 🎮 Deploy no PS4

### 1. Via FTP (GoldHEN)

```bash
# Conectar
ftp 192.168.0.17 2121

# Criar diretórios
mkdir /data/PS4NeuralEngine
mkdir /data/PS4NeuralEngine/model
mkdir /data/PS4NeuralEngine/shaders
mkdir /data/PS4NeuralEngine/captures

# Upload modelo
put manifest.json /data/PS4NeuralEngine/model/
put weights.bin /data/PS4NeuralEngine/model/

# Upload shaders (.sb files)
put *.sb /data/PS4NeuralEngine/shaders/

# Upload PRX
put ps4_neural_engine.prx /data/GoldHEN/plugins/
```

### 2. Via PKG Installer (Recomendado)

```bash
# No PS4: instalar PKG
# Settings > Debug > Game > Package Installer
# Selecionar ps4_neural_engine_installer.pkg
```

### 3. Ativar PRX

```bash
# Editar /data/GoldHEN/plugins.ini
# Adicionar em [default]:
# ps4_neural_engine.prx

# Ou usar o installer PKG (faz automaticamente)
```

### 4. Reiniciar GoldHEN

- **Settings > GoldHEN > Restart GoldHEN**
- Ou reiniciar console

---

## 🎯 Uso no Jogo

### Atalhos de Controle

| Combinação | Ação |
|------------|------|
| **L3 + L1 + Triangle** | Toggle Neural Engine ON/OFF |
| **L3 + L1 + Circle** | Toggle Telemetria (CSV + BMP) |
| **L3 + L1 + Cross** | Mostrar Stats (FPS, VRAM, Latency) |
| **L3 + L1 + R3 + Circle** | Desconectar GitHub (limpar token) |
| **L3 + R3 + L1 + R1 + Square** | Parar Plugin |

### Notificações

- `[PNE] Neural engine ENABLED/DISABLED`
- `[PNE] Telemetry STARTED/STOPPED`
- `[PNE] Frames: 1234, Avg: 5.23ms, VRAM: 1024MB`
- `[PNE] Plugin loaded - L3+L1+Triangle to enable neural`

---

## 📊 Telemetria

### Arquivos Gerados

```
/data/PS4NeuralEngine/captures/
├── frametimes.csv    # ticks,frequency,title_id,display_buffer,delta_ticks,frametime_ms
├── frame_00000001.bmp
├── frame_00000002.bmp
└── ...
```

### Upload para GitHub (OAuth Device Flow)

1. **L3 + L1 + Circle** → Inicia Device Flow
2. No PC/celular: abrir URL mostrado, digitar código
3. **L3 + L1 + Cross** → Preview → Confirma upload
4. Arquivos vão para `demolidorreddragons/NR/captures/`

---

## ⚙️ Configuração Avançada

### `/data/PS4NeuralEngine/config.json`

```json
{
  "neural": {
    "enabled": true,
    "quality_mode": "balanced",  // "quality", "balanced", "performance"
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

---

## 🐛 Debug & Troubleshooting

### Logs

```bash
# Ver log do installer
cat /data/GoldHEN/ps4_neural_engine_install.log

# Ver klog (via GoldHEN TCP 12800 ou UART)
# [PNE] plugin_load
# [PNE] Neural engine initialized successfully
# [PNE] Neural thread started
```

### Problemas Comuns

| Sintoma | Causa | Solução |
|---------|-------|---------|
| Plugin não carrega | PRX signature errado | Verificar `create-fself`, title ID `0x3800000000000011` |
| GPU Hang | Barrier/fence faltando | Verificar `pne_compute_barrier` entre dispatches |
| OOM | VRAM excedida | Reduzir `max_intermediate_size`, usar FP8 |
| Sem MVs | Adapter errado | Verificar `title_id`, forçar adapter em config |
| Crash no hook | GNM version mismatch | Adapter genérico como fallback |

### Métricas Alvo

| Métrica | Target | Crítico |
|---------|--------|---------|
| Neural latency | < 6ms | ✅ |
| VRAM overhead | < 1.5 GB | ✅ |
| Zero GPU hangs | 100% | ✅ |
| SSIM vs native | > 0.95 | ⚠️ |

---

## 📝 Checklist de Validação

### Pré-Deploy
- [ ] PRX SHA-256 matches build artifact
- [ ] `manifest.json` válido (71 blocos, 153 tensores)
- [ ] `weights.bin` SHA-256 `36c005a3...`
- [ ] Shaders `.sb` em `/data/PS4NeuralEngine/shaders/`

### Pós-Deploy (no console)
- [ ] PRX aparece em `/data/GoldHEN/plugins/`
- [ ] `plugins.ini` tem entry `[default] ps4_neural_engine.prx`
- [ ] GoldHEN restart não dá erro
- [ ] L3+L1+Triangle → notificação "Neural engine ENABLED"
- [ ] Jogo roda sem crash por 5+ min
- [ ] Telemetria gera `frametimes.csv` válido
- [ ] Neural latency < 16ms (60fps)

---

## 🔄 Atualizações

### Patch PKG (Delta)

```bash
# Gerar patch apenas com PRX atualizado
./tools/build_patch.sh --base-pkg 015 --new-prx ps4_neural_engine.prx
```

### Hot-reload de Modelo

```bash
# Substituir arquivos em /data/PS4NeuralEngine/model/
# Toggle neural OFF → ON (L3+L1+Triangle 2x)
# Recarrega manifesto e pesos
```

---

## ⚖️ Licenças & Legal

| Componente | Licença | Nota |
|------------|---------|------|
| Código PRX/Installer | MIT | `LICENSE` no repo |
| OpenDLSS-NR (referência) | MIT | `clshortfuse/OpenDLSS-NR` |
| Pesos DLSS 5 | **PROPRIETÁRIO NVIDIA** | **NÃO INCLUÍDOS** - você deve fornecer |
| GoldHEN SDK | BSD-3 | Incluído no build |

**⚠️ IMPORTANTE:** Pesos do DLSS 5 são **propriedade da NVIDIA**. Este projeto **não distribui pesos**. Você deve obter/treinar seus próprios pesos compatíveis com a arquitetura OpenDLSS-NR 310.8.3.

---

## 📞 Suporte

- **Issues:** GitHub Issues no repo `demolidorreddragons/NR`
- **Logs:** Sempre anexe `frametimes.csv` + `install.log` + `klog`
- **Hardware:** PS4 Pro 14.02 + GoldHEN 2.4b18.14 (outros não testados)

---

*Última atualização: 2026-11-28*