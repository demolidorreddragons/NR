# Caminhos no PS4 Pro e erros de componentes por versão (0.18–0.28)

Documento pedido por Deniz em 2026-12-14. Registra **todos os caminhos
conhecidos no PS4 Pro ligados ao NR/DLSZIKA que não são simplesmente "o
instalador"** (plugin fora do PKG, pesos/manifesto, config, opt-ins,
staging de PKGs, logs, coredumps, app instalado pelo sistema) e **todos
os erros de componentes por versão, com causa**.

Legenda de evidência — nada aqui é afirmado além do que foi provado:

- **Provado**: lido/confirmado no aparelho (readback FTP, klog, tela de
  Deniz) ou no código que roda no aparelho.
- **Esperado**: caminho que o código procura/cria, sem confirmação de
  existência atual no aparelho.
- **Ausente (provado)**: procurado no aparelho e não encontrado.
- **Histórico**: existiu em versão antiga; pode não existir mais.

Estado na data deste documento: main `cfe89744` (DLSZIKA experimental
0.27 mergeada, transferida, instalada e testada por Deniz — menu e
bolinha **não abriram**); 0.28 no PR #205, **não mergeada, não
transferida, não instalada**. Console: PS4 Pro (Neo/GFX8), fw 14.02,
GoldHEN, jogo de teste God of War Ragnarök (CUSA34384).

---

## 1. Caminhos no PS4 Pro

### 1.1 Fora do PKG — não vêm do instalador (stage manual/workflow)

Estes arquivos **não estão dentro do PKG** e desinstalar o app **não**
os remove. São a causa clássica de "instalei a versão nova mas o
comportamento é o antigo".

| Caminho | O que é | Evidência |
|---|---|---|
| `/data/GoldHEN/plugins/ps4_neural_engine.prx` | Plugin GoldHEN que roda dentro do jogo (menu in-game, bolinha, neural, FG). O instalador copia de `/app0/ps4_neural_engine.prx` para cá; entre instalações, o arquivo que vale é este. | Provado (klog `plugin_load`, readback FTP) |
| `/data/GoldHEN/plugins.ini` | Registro do plugin no GoldHEN (seção `[default]` aponta para o PRX acima). Sem esta linha o plugin não carrega. | Provado (preflight somente leitura) |
| `/data/GoldHEN/ps4_neural_engine_dlszika_manifest.json` | Manifesto do modelo cedido DLSZIKA (82.095 B). Staged por workflow, fora do PKG. | Provado (hash conferido no stage; `dlszika_export verified=1`) |
| `/data/GoldHEN/ps4_neural_engine_dlszika_weights.bin` | Pesos do modelo cedido (147.695.410 B). Staged por workflow, fora do PKG. Dispatch segue gated (ver §2, neural). | Provado (hash conferido; verificação no aparelho) |
| `/data/GoldHEN/ps4_neural_engine_packed_stage.bin` | Stage empacotado auditado alternativo (147.683.778 B esperados). | **Ausente (provado)**: `export_verify verified=0 reason=missing` |
| `/data/GoldHEN/ps4_neural_engine_boundary_vectors.bin` | Vetores de fronteira para validar dispatch do modelo cedido. | **Ausente (provado)** — um dos blockers do dispatch |
| `/data/pkg/DLSZIKA-experimental-0.2X.pkg` | PKGs staged por transferência (FTP) aguardando instalação manual. Últimos readbacks: 0.25 `b9d278b0…`, 0.26 `de3c9ff5…`, 0.27 `56a24781…` (6.619.136 B cada). | Provado (readback do stage) |
| `/data/pkg/old/` | PKGs antigos arquivados pelo workflow de archive (renomeação FTP com readback). | Provado (archive run com readback) |
| `/data/pkg/PS4-Neural-Engine-015.pkg` e variantes `-006-…`, `-015-…` | Staging histórico pré-nomenclatura DLSZIKA. | Histórico/provado em preflight antigo |
| `/user/data/pkg/PS4-Neural-Engine-015.pkg` | Fonte referenciada pelo `app.json` da instalação antiga. | Histórico/provado em auditoria FTP |
| `/data/GoldHEN/config.ini` | Config do GoldHEN (FTP, klog, BinLoader, plugins). Não é do NR; não editar sem motivo. | Provado (listado; conteúdo não lido integralmente) |
| `/data/GoldHEN/payloads.ini`, `/data/GoldHEN/payloads/` | Registro de payloads do GoldHEN. | **Ausente (provado)** na probe somente leitura (BinLoader ligado, sem payloads.ini) |

### 1.2 Opt-ins por arquivo-token (default: ausentes = desligado)

O plugin só arma certos caminhos se o arquivo existir com o token
exato. Ausência é o estado normal e seguro.

| Caminho | Arma o quê | Evidência |
|---|---|---|
| `/data/GoldHEN/ps4_neural_engine_gpu_display_enhance.txt` | Token `PNE_GPU_DISPLAY_ENHANCE_V1`: submit GPU de enhance/display (desde 0.26; antes era hardcoded ligado — causa do freeze da 0.25). | Esperado ausente (default off) |
| `/data/GoldHEN/ps4_neural_engine_own_flip.txt` | Own-flip do Frame Generator. | Esperado (opt-in; menu também arma) |
| `/data/GoldHEN/ps4_neural_engine_fg_synthesis.txt` | Síntese de frame do FG. | Esperado (opt-in; menu também arma) |
| `/data/GoldHEN/ps4_neural_engine_fg_substitute.txt` | Substituição de frame do FG. | Esperado (opt-in; menu também arma) |

### 1.3 Escritos pelo instalador/app/plugin em runtime

| Caminho | Quem escreve | Evidência |
|---|---|---|
| `/data/GoldHEN/ps4_neural_engine_config.txt` | App (menu da bandeja) e plugin: config V10 (tema, multiplicador, efeitos, perfis por jogo). Sobrevive à troca de versão — tema/ajuste antigo pode mascarar default novo (aconteceu na 0.22). | Provado (config salva/lida; `config corrupt` na 0.21, ver §2) |
| `…_config.txt.pne-tmp`, `…_config.txt.pne-bak`, `…_config.txt.tmp` | Temporário/backup da gravação atômica da config. | Esperado (código do app/plugin) |
| `/data/GoldHEN/ps4_neural_engine_install.log` | Instalador: resultado da cópia do PRX e registro. | Provado (preflight) |
| `/data/GoldHEN/ps4_neural_engine_pkg_installed.txt` (+ `.pne-tmp`) | Marcador de versão instalada gravado pelo instalador. | Esperado (código do instalador) |
| `/data/GoldHEN/ps4_neural_engine_menu.log` | App: log do menu da bandeja. | Esperado (código do app) |
| `/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-tmp` | Temporário da cópia atômica do PRX. | Provado em preflight antigo |
| `/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-bak` (código atual) / `.pne-backup`, `.pne-backup.001` (histórico) | Backup do PRX anterior. Identidades divergentes já foram encontradas entre ativo/backup/manifesto — não restaurar sem conferir hash. | Provado (auditoria FTP; conflito registrado) |
| `/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-release.ini` | Manifesto de release ao lado do PRX (histórico). | Provado em preflight antigo |
| `/data/GoldHEN/plugins.ini.pne-tmp`, `plugins.ini.pne-bak` / `.pne-backup`, `plugins.ini.predeploy.bak` | Temporário/backup do registro do plugin. | Provado/esperado |
| `/data/PS4NeuralEngine/captures/` (+ `frametimes.csv`), `/data/PS4NeuralEngine/logs/` | Capturas/diagnóstico antigos do plugin. | Histórico/esperado |
| `/data/GoldHEN/plugins/ps4_neural_engine_00X.prx` (002–005), `….prx.new`, `….prx.predeploy.bak` | PRXs de deploys antigos. | Histórico |

### 1.4 Instalado pelo sistema (Package Installer) — não editar à mão

| Caminho | O que é | Evidência |
|---|---|---|
| `/user/app/PNEU00001/app.pkg` | App NR instalado (Title ID `PNEU00001`). Instalar por cima falha ("pacote já está instalado") — desinstalar a antiga antes. | Provado (auditoria FTP; relato de Deniz) |
| `/user/app/PNEU00001/app.json`, `app.xml`, `eboot.bin`, `ps4_neural_engine.prx` (dentro do app, montado como `/app0/…`) | Metadados e binários do app; o PRX daqui é a **fonte** que o instalador copia para `/data/GoldHEN/plugins/`. | Provado/esperado |
| `/user/appmeta/PNEU00001/` | Metadados de apresentação do app na bandeja. | Esperado (sistema) |
| `/user/app/PNEU00004/…` | App legado/scaffold antigo. Não tocar sem motivo. | Provado em preflight antigo |
| `/user/patch/PNEU00001/` | Patch do app, se um dia existir (hoje os PKGs são base completa, não patch). | Esperado ausente |

### 1.5 Logs e coredumps do sistema

| Caminho | O que é | Evidência |
|---|---|---|
| `/user/data/sce_coredumps/CUSA34384_1797283524/` (`.sorbisdmp`) | Coredump do freeze/CE-34878-0 da 0.25 no God of War Ragnarök. | Provado (crash reporter no klog pós-reboot) |
| `/user/data/sce_coredumps/CUSA34384_1797211815/` | Coredump do crash do detour de pad da 0.22. | Provado (klog) |
| `/data/sce_logs/` (`console.log`, `system.log`, `log.bin`) | Logs do sistema. | Esperado (sistema) |
| `/data/Loader_Logs.txt`, `/data/pne.log`, `/user/data/pne.log`, `/data/install.log`, `/data/memory.log`, `/data/pkg/install.log` | Logs históricos de loader/instalação. | Histórico/esperado |

---

## 2. Erros de componentes por versão (0.18–0.28)

Componentes: **app** (menu da bandeja), **menu** in-game, **bolinha**
(FPS/temperatura), **pad** (hook do controle), **neural** (DLSZIKA
próprio MLP + cedido), **FG** (Frame Generator), **shader/GPU** (PM4).
"Prova" = tela de Deniz e/ou klog; teste de host/CI verde **não** é
prova de funcionamento no console.

### 0.18 (PKG 018) — app nem abria
- **App**: CE-34878-0 ao abrir. Causa: imports diretos
  `libSceUserService`/`libScePad` não resolvidos
  (`PRX_NOT_RESOLVED_FUNCTION`) antes do `main`. Correção (PR #186):
  `LoadStartModule`+`dlsym` fail-closed + gate allowlist de imports.
- **Menu/bolinha/neural/FG/shader**: sem prova nesta versão.

### 0.19 (PKG 019) — app abre, Exit crasha
- **App**: abriu, estética reprovada por Deniz; **Exit deu CE-34878-0
  (sinal 12)**. Causa: caminho de saída via syscall bloqueada.
  Correção posterior: `sceSystemServiceLoadExec` em runtime.
- **Instalação**: instalar por cima falhou ("pacote já está
  instalado") — regra permanente: desinstalar a antiga antes.
- **Neural cedido**: pesos de 147 MB separados no console, gated,
  `dispatch=0` (7 blockers de semântica: wiring/shapes de ativação não
  declarados, attrs vazios 106/106, ordem interna de pesos, framing,
  pré/pós-processo, boundary vectors). Nunca foi dependência do app.

### 0.20 (PKG 020) — plugin não carregava, app esticado
- **Plugin/menu/bolinha**: Cima+X não fazia nada. Causa: instalador
  copiava o PRX `0644` sem `+x`; GoldHEN falhava `VOP_ACCESS`
  (`0x8002000d`), `Loaded 0 plugin(s)`. Correção: PRX `0755`,
  chmod fail-closed.
- **App**: menu esticado tela cheia, fundo xadrez/dither, valores
  desalinhados. Causas: buffer VideoOut 3840×2160 em vez de pane
  1920×1080; fundo `memset(0x10)` com alpha vazando frame anterior;
  layout/fonte desalinhados.

### 0.21 (PKG 021) — menu atrasado e sem navegação
- **Menu**: demorou a aparecer após Cima+X; direcional/botões só
  respondiam ao jogo (sem hook de pad, input não era suprimido).
- **Bolinha**: não apareceu — bloqueada por
  `index_identity_unproven`/`scanout_timing_unproven`.
- **Neural**: `dispatch=0`; executor cedido não existia no plugin
  (só wiring/log). **FG**: `authorized=0`. **Shader**:
  `gpu_enhance ready=0`.
- **Config**: salva e depois lida como `config corrupt` com o mesmo
  FNV — save gravava NUL final que o parser recusava (corrigido na
  0.22: gravar 72 B, aceitar exatamente um NUL final).

### 0.22 (PKG 022) — crash ao carregar o plugin
- **Pad (causa raiz)**: detours em `scePadRead`/`scePadReadState`
  instalados sobre **thunks de importação** `jmp [rip+disp32]` do
  libScePad; prólogo copiado sem relocar o deslocamento RIP-relativo
  → `HOOK_CONTINUE` saltou para endereço errado → SIGSEGV no load,
  jogo nem abriu. Correção de método: hook por slot GOT do jogo
  (nunca detour no thunk), só no Cima+X, restaura no Exit.
- **App**: abriu no tema salvo antigo (Carbon Pro) em vez do default
  Minimal White; navegação lentíssima (redraw completo por frame em
  memória WC, input 1×/frame, sem auto-repeat). Correções: app
  separado do in-game, dirty-only, poll ~8 ms, auto-repeat, config
  V10 migra tema uma vez.
- **Shader**: blob embutido pré-MLP (1052 B) velho — gates passaram a
  barrar gerar app nomeando o refresh (feito na 0.23, 940 B).
  `image_enhance.comp` acima do teto do formato `.sb`
  (`chunkusagebaseoffsetdwords` uint8, ~1016 B) — encolhido sem mudar
  a matemática (brute-force bit-exact).
- **Neural próprio**: MLP quase nulo em A8 (sat/diff sem normalizar
  profundidade) — `depth_shift` nos 3 espelhos CPU/shader/simulador.
- **Config**: `effects_enabled` ignorado no resolve (OFF ainda ligava
  neural/FG); config corrompida ligava neural 1x. Corrigidos na
  auditoria linha a linha (commit `05662f2`).

### 0.23 (PKG 023) — app aprovado na estética, jogo sem nada
- **App**: estética Minimal White aprovada por Deniz; navegação
  melhorou mas continuou bem lenta (requisito: instantânea);
  barrinha com trilho azul (corrigido: só branco/cinza).
- **Menu/bolinha**: Cima+X não abriu menu, sem bolinha, sem FG/neural
  visível. Klog: hook GOT ativou (`pad_hooks active=1 slots=1`, sem
  crash — método novo provado), mas `drawn=0 written=0`,
  `bubble_blocker=scanout_timing_unproven`.
- **Causas (provadas na 0.24)**: matcher de identidade de buffer
  exato-ou-lag1 estruturalmente impossível com `pending=2` (a equação
  real é `current=(submitted−pending) mod 3`, 106/106 amostras);
  malloc de 16,6 MB + staging dentro do jogo morria antes de
  rasterizar (`attempts=867 drawn=0 raster=0`).

### 0.24 (PKG 024) — menu parcial/piscando, jogo lento, sem bolinha
- **App**: menu fora do jogo **ok** (Deniz). Navegação instantânea
  (dirty row-bands, triple buffer, poll 1 ms), barrinha branco/cinza.
- **Menu/bolinha (causa provada na 0.25)**: o gate **provou** e o
  hook ativou, mas um único desenho acoplado menu+bolinha levou
  **906 ms** (`written=1400040 draw_us=906329`): blend volátil
  read-modify-write de 1,38 Mpx na thread de flip sob lock, redesenho
  a cada flip, alvo reciclado ~9× durante o desenho → menu parcial/
  piscando, bolinha sobrescrita, thread de flip faminta, jogo lento.
- **Build**: CI vermelho por static local com lambda emitindo
  `__cxa_guard_acquire` e arrastando imports pthread/signal para o
  eboot (classe do crash da 0.18). Correção: índice de glifos
  `constexpr`, allowlist intacta.
- **Neural/FG**: validador PM4 exigia shader type 0 e rejeitava todo
  DCB real (bit1 do header = compute = 2); jitter cumulativo do FG
  travava `cadence_unstable` para sempre. Ambos corrigidos sem
  relaxar gate. Midpoint own-flip inviável neste título
  (`pending>=1` sempre, 30 fps); substitute é o caminho.

### 0.25 (PKG 025) — freeze/CE-34878-0 bem no Cima+X
- **Menu/bolinha**: bolinha desacoplada/primeiro, caches pré-construídos
  fora da thread de flip — mas Deniz reportou freeze, tela preta e
  CE-34878-0 **exatamente ao apertar Cima+X**. Klog pós-reboot sem
  linhas do plugin; coredump em
  `/user/data/sce_coredumps/CUSA34384_1797283524/`.
- **Causas (auditoria da 0.26)**: toggle armava o primeiro submit real
  de compute + `sceGnmSubmitDone` síncrono na thread do jogo
  (destravado pelo fix do NOP do driver no validador PM4); opt-in de
  display hardcoded ligado; thread de flip bloqueando no CacheLock
  atrás de prebuild frio; primeiro blit do menu inteiro sem cap com
  deadline decidido antes da bolinha; scoring sob StateLock; pad GOT
  com prot hardcoded e cache sem revalidar.
- **Temperatura**: `--` honesto, `temperature_sensor=unqualified`
  (nenhum sensor qualificável encontrado até aqui).

### 0.26 (PKG 026) — sem crash, mas menu/bolinha não abriram
- **Correções**: GPU só com token exato (default off), sem
  `SubmitDone` no hook; flip trylock (`cache_busy` pula frame);
  menu calibrado em fatias; pad GOT só RELRO com restauração de prot
  original e cache revalidado; unload com join.
- **Menu/bolinha (klog run 49419387392)**: toggle/hook funcionaram
  (`pad_suppressed` subindo), `bubble_gate ready`, mas 62
  `overlay_diag` com `drawn=0 written=0`,
  `menu_blocker=menu_cache_unbuilt`,
  `bubble_blocker=bubble_cache_unbuilt`, `attempts` congelado em 5.
- **Causa real (provada na 0.27)**: não era o cache. O gate de
  "frescor" comparava a idade do flip com metade do intervalo de
  cadência; com `pending=2` a 30 fps todo flip nasce com ~66 ms
  (log: 68–101 ms) contra limite de 16,6 ms — **todo evento era
  "stale", desenho zerado para sempre**. Os blockers de cache eram
  foto velha das 5 primeiras tentativas. E a 0.26 ainda escondia o
  menu na 1ª sessão (só bolinha; 2ª sessão só fatia de calibração).

### 0.27 (PKG 027) — menu/bolinha de novo não abriram
- **Correções**: idade stale não bloqueia desenho (alvos do
  `currentBuffer` lido na hora); menu inteiro no primeiro Cima+X;
  cache miss constrói inline no mesmo flip; latch reseta por sessão;
  orçamento 8→16 ms.
- **Menu/bolinha (klog run 49430532311)**: `drawn=1 written=0`,
  `bubble_written=0 menu_written=0` em 61/61 diagnósticos;
  `menu_blocker=menu_cpu_disabled_session` +
  `bubble_blocker=bubble_budget_exceeded` (49/61), alternando
  `cache_busy` (12/61); `menu_est_us=311398` contra `budget=16384`;
  `pad_suppressed` subindo (toggle/hook ok), sem crash.
- **Causa (auditoria da 0.28)**: modelo de custo se envenenava —
  extrapolava fatia de calibração de 131 kpx para o painel inteiro
  de 1,38 Mpx, somava +25% de margem a cada recalibração e contava
  pixels da bolinha como spans. Estimativa de 311 ms → orçamento
  recusava todo flip → latch desligava a sessão → `written=0` para
  sempre. `drawn=1` com `written=0` era o flag mentindo.

### 0.28 (PKG 028, PR #205) — correção de conceito, sem prova ainda
- **Não mergeada/transferida/instalada** na data deste documento.
  CI do PR verde (build-prx-and-pkg, telemetry) — isso não é prova
  no console.
- **Correção de conceito (não só remover gate)**: modelo de custo
  honesto (custo medido para a mesma forma, sem margem composta,
  teto de 2 µs/px, bolinha sem spans inflados); orçamento vira
  **degradação** (painel opaco com escrita pareada rápida naquele
  flip) em vez de recusar/desligar; estimativa/deadline/pending são
  só diagnóstico; contenção de cache redesenhada (desenho bloqueia
  brevemente num prebuild finito, prebuild cede com trylock);
  `drawn` só conta flip com `written>0` naquela chamada.
- **Esperado na tela (a provar)**: Cima+X uma vez → menu à esquerda
  (translúcido ou opaco degradado) + bolinha FPS no topo direito;
  log com `written>0`, blockers `none`, sem `menu_cpu_disabled`.

### Componentes sem prova no console em nenhuma versão até a 0.27
- **Bolinha FPS+temperatura estável e legível na tela**: redonda
  provada uma vez em build antiga (2026-12-13, pequena/ilegível);
  nas 0.21–0.27 não apareceu ou foi sobrescrita. Temperatura segue
  `--` sem sensor qualificado.
- **Neural visível no display**: MLP próprio espelhado CPU/shader e
  testado no host; submit visível no aparelho sem prova
  (`may_submit=0` no candidato diagnóstico; opt-in default off
  desde a 0.26). Ceded segue gated pelos 7 blockers.
- **FG apresentando frame gerado**: nenhum frame gerado foi
  apresentado ainda; blockers restantes são de aparelho (prep
  surface → prova stage-1 → calibração de custo 4K → decisão →
  stage-2), sem relaxar `pending==0` do midpoint.
- **Shader display submit**: dispatch em superfície própria e fence
  provados historicamente; enhance visível no display sem prova.

---

## 3. Regras que estes erros ensinaram

1. Plugin nunca derruba o jogo: fail-closed, hooks só no Cima+X,
   restaura no Exit, nunca detour em thunk `FF 25`.
2. Nenhum gate/cache/orçamento/deadline pode zerar o desenho em
   silêncio para sempre: orçamento degrada, estimativa é diagnóstico,
   `drawn` só com escrita real, blocker nomeado no log.
3. Arquivo fora do PKG (PRX, config, pesos) sobrevive à troca de
   versão — conferir identidade/hash antes de culpar a versão nova.
4. Log de instalação/CI verde não é funcionamento: prova é a tela de
   Deniz + klog com `written>0` e blockers `none`.
5. Nada travado em gate passa sem corrigir antes de gerar o app;
   não existem defeitos aceitáveis; transferência só com autorização
   de Deniz, uma por vez.
