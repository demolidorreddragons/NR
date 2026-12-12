# DLSZIKA — neural cedido, sem NVIDIA, alvo PS4 Pro

Nome dado por Deniz em 2026-12-12. Arquivos cedidos no PC:
`models/test/manifest.json` (67 blocos, 157 tensores, float16,
NCHW, total_size 147675136) e `weights.bin` (147695410 bytes).
Discovery provou: sem GPU NVIDIA no PC, NGX black-box, sem
referência instrumentada. Rota NVIDIA está morta e não é necessária.

## Implementado
- Loader fail-closed do manifesto cedido (`ceded_neural.*`):
  valida dtype/layout/shape/offset/size, duplicados, overlap de
  pesos, perfil 67/157/total e tamanho+SHA-256 dos pesos.
- Referência CPU da transição evidenciada no grafo pinado:
  GEMM 2c→c f16, nearest 2×, `+skip*scale` FMA f16, E4M3,
  token-major NHWC. Custo medido no teste host.
- Custo/forma por transição para o caminho GCN8 atrás dos gates
  existentes; fallback CPU é a referência acima.

## Bloqueio exato de semântica (não inventado)
Manifesto não declara: tipo de operação por bloco, ordem do grafo,
ativação, pré/pós-processamento, ordem interna dos pesos nem onde
fica o `transitionScale`. `ceded_semantics_complete()` segue
false e nenhum dispatch neural é ligado por este trabalho.
Sem isso, DLSZIKA não pode ser declarado funcionando no PS4 Pro.
