# NR — PS4 Neural Engine 🎮✨

> Renderização neural, frame generation e uma bolinha de FPS/temperatura
> rodando direto no **PS4 Pro (GoldHEN)** — sem PC, sem nuvem, sem NVIDIA.

Bem-vindo(a)! Este é o projeto do **Deniz** para espremer o máximo do
PS4 Pro: pegar o frame que o jogo já desenhou, melhorar a imagem com uma
rede neural (**DLSZIKA**), gerar frames intermediários (**FG**) e mostrar
tudo funcionando numa bolinha simples no canto da tela.

Se você é desenvolvedor(a) e caiu aqui agora: este README te conta o que
existe, o que já foi provado no console, o que ainda falta — sem marketing.
Aqui a regra é simples: **nada é "pronto" sem prova**. Log não é tela,
teste no host não é console, e cópia de frame nunca é vendida como frame
gerado.

---

## O que é cada peça

| Peça | O que faz |
|---|---|
| **Bolinha** | Círculo simples no canto superior esquerdo com FPS (e temperatura quando houver sensor qualificado; sem sensor mostra `--`). Liga/desliga no jogo com **Cima + X**. |
| **Pixels** | Captura coerente de frames do buffer de tela do console (genérico, via registro de display buffers — não é por jogo). |
| **Shader GPU** | Realce de imagem em compute GCN8 (`.comp` → SPIR-V → `.sb` validado fail-closed). |
| **DLSZIKA** | A rede neural do projeto, portada dos arquivos cedidos pelo Deniz (manifesto + pesos). Grafo provado de **106 blocos**, entrada cor + profundidade + vetores de movimento em 1080p, saída 4K. Roda no PS4 Pro, sem NVIDIA. |
| **FG (Frame Generator)** | Estima movimento entre frames, sintetiza o frame do meio e apresenta substituindo um flip, com fallback honesto. |
| **Export** | Leva manifesto + pesos do DLSZIKA pro console com tamanho/SHA verificados e readback. |
| **Deploy** | Só instala artefato do HEAD exato da `main` (`BUILD_HEAD_SHA == MAIN_HEAD_SHA`), nunca "o último verde". |
| **Menu/config** | App na tela de jogos que abre só o menu de configuração (perfil por jogo, multiplicador 1x–10x, FG Off/2x/Auto…). |

## Estado honesto por componente

Atualizado em 2026-12-12. "Provado" = evidência no console ou teste
genuíno no host, conforme indicado. O checklist completo, com o log
esperado de cada componente, está em
[`docs/NEXT_VERSION_AUDIT.md`](docs/NEXT_VERSION_AUDIT.md).

| Componente | Estado | Falta |
|---|---|---|
| Bolinha simples | Código mergeado (PRs #138/#141), círculo sólido, ~4.513 px/flip | Prova visual redonda/não deformada na tela |
| Pixels | ✅ Provados no console (`cur_ok=1 prev_ok=1`) | — |
| Shader GPU | Corrigido no host (offset de user-data, encode verificado, PRs #133/#139) | Self-test no aparelho (`mismatches=0`) |
| DLSZIKA | Loader do schema real, grafo 106 blocos, kernels CPU Conv/Attention/Linear/LayerNorm, reescrita Jaguar/GCN, entradas empacotadas, quantização com erro medido (PRs #144/#145/#150/#152/#153) | Wiring das ativações e dispatch ligado no PS4 |
| FG | Síntese otimizada (1080p ~9,9 ms no host), pipeline de substituição, gate anti-cópia (PR #148; #155 em correção) | Apresentação provada no console; 4K ainda acima do orçamento |
| Export | Staging corrigido pro par real manifesto+pesos, SHA decodificado (PRs #146/#150) | Arquivo confirmado no console |
| Deploy | ✅ Artefato pinado no HEAD da main (PR #143) | — |
| Menu/config | Plugin lê config; app de menu existe | Menu instalado + prova visual |
| Flicker | Sem toast no load | Reteste visual na build nova |

Todo load do plugin loga uma linha `component_status` com o estado de
todos os componentes — nenhum componente some em silêncio do log.

## Últimas alterações (dez/2026)

Resumo do que entrou recentemente — detalhe por PR no GitHub:

- **#138/#141 — Bolinha simples**: a lente de vidro deformava no gameplay;
  virou círculo sólido opaco com borda branca, menor e muito mais barato
  de desenhar, com diagnóstico honesto no log.
- **#139 — Shader GPU**: encode verificado com sentinela/guards; só arma
  com extents exatos, senão falha fechado sem submeter nada.
- **#140/#148 — FG**: apresentação substituindo o próximo flip (a fila
  nunca zera neste título, então midpoint puro não apresentava), síntese
  otimizada coarse-to-fine e pipeline atrasado documentado como tal.
- **#141–#143 — Log e deploy**: `component_status` em todo load e deploy
  que só aceita artefato do HEAD certo da `main`.
- **#144/#145/#150 — DLSZIKA loader**: manifesto real lido como ele é
  (schema de verdade, SHA como 4×uint64), fail-closed em qualquer
  divergência. A rota NVIDIA foi descartada: não tem e não precisa.
- **#146 — Export**: staging acha o par real `manifest.json` + `weights.bin`
  e envia como unidade com readback e rollback.
- **#147 — Auditoria da próxima versão**: checklist por componente com o
  log esperado de cada um ([`docs/NEXT_VERSION_AUDIT.md`](docs/NEXT_VERSION_AUDIT.md)).
- **#152/#153 — DLSZIKA grafo completo**: 106 blocos provados
  (Conv×64, Attention×16, Linear×16, LayerNorm×8), kernels CPU,
  reescrita das operações pro Jaguar/GCN sem simplificar a matemática,
  entradas cor+profundidade+movimento empacotadas e quantização com
  erro medido (só recomenda com SNR acima do limiar declarado).
- **#155 — FG honesto** (em correção): gate exige interpolação exata
  500/500; cópia ou quase-cópia nunca conta como frame gerado.

## Como buildar e testar

Pré-requisitos: CMake ≥ 3.16 e um compilador C++17. Os testes de host
não precisam de console nem de SDK do PS4.

```bash
cmake -S . -B build -DPNE_HOST_TEST=ON
cmake --build build
ctest --test-dir build --output-on-failure
python3 -m pytest tools/tests   # ferramentas Python (staging, discovery…)
```

No CI (GitHub Actions):

- `host-tests.yml` — testes de host/telemetria.
- `ps4-prx.yml` — cross-build do PRX/PKG com OpenOrbis v0.5.4 pinado.

⚠️ Build verde **não** prova que roda no console. Prova de verdade é
klog + tela, e a gente escreve isso em todo PR.

## Arquitetura em 30 segundos

```
Jogo ──flip──▶ hook de apresentação ──▶ captura de pixels (buffers registrados)
                                            │
                    ┌───────────────────────┼────────────────────────┐
                    ▼                       ▼                        ▼
                 Bolinha               DLSZIKA (neural)         FG (síntese)
              (FPS/temp)          cor+depth+motion → 4K     frame do meio
                    └───────────────────────┼────────────────────────┘
                                            ▼
                              flip pro display (com fallback)
```

- Alvo: **PS4 Pro (Neo/GFX8), GoldHEN, firmware 14.02**.
- Toggle no jogo: **Cima + X** (só apertar).
- Captura genérica pelo registro de display buffers do console — nada de
  caminho específico por jogo. Primeiro título de teste: God of War
  Ragnarök (3 buffers 3840×2160 registrados).
- Gates fail-closed em tudo: sem prova, não liga; sem sensor, `--`;
  sem síntese real, FG não apresenta como gerado.

## Roadmap

1. Prova visual da bolinha simples + self-test do shader no aparelho.
2. Export do DLSZIKA confirmado no console (`export_verify verified=1`).
3. Wiring das ativações do DLSZIKA e dispatch GCN8/PM4 direto.
4. FG apresentando síntese real no console, custo dentro do orçamento.
5. Menu instalado na tela de jogos + config provada.
6. Pacote final: bolinha FPS+temperatura, DLSZIKA e FG funcionando,
   clean code, tudo revisado e testado.

## Como contribuir

Leia o [`CONTRIBUTING.md`](CONTRIBUTING.md) — é curto e direto. Em resumo:
branch + PR, checks verdes genuínos no mesmo HEAD, nada de simplificar
shader, relaxar validador ou aceitar placeholder pra ficar verde.

Índice completo da documentação: [`docs/README.md`](docs/README.md).

## ☕ Cafezinho

Se o projeto te ajudou ou você curtiu a ideia, um cafezinho é muito
bem-vindo! O botão **Sponsor** aparece no topo do repositório quando o
GitHub Sponsors estiver habilitado na conta do Deniz — o passo a passo
está em [`docs/SPONSORS.md`](docs/SPONSORS.md). Obrigado! ❤️

## Avisos honestos

- Projeto experimental de homebrew. Use por sua conta e risco.
- Pesos/modelo do DLSZIKA **não** estão neste repositório público e não
  são redistribuídos aqui.
- Nada aqui promete paridade com DLSS/PSSR comerciais — a meta é
  funcionar de verdade no hardware do PS4 Pro, com prova.

---

Feito com teimosia e evidência. 🐙
