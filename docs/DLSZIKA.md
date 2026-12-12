# DLSZIKA — neural cedido, sem NVIDIA, alvo PS4 Pro

Nome dado por Deniz em 2026-12-12. Rota NVIDIA está morta e não é
necessária: discovery provou sem GPU NVIDIA no PC, NGX black-box,
sem referência instrumentada.

## Schema real evidenciado (discovery 2026-12-12)

`models/test/manifest.json` (82095 bytes, SHA-256
`8a6db9b9565b0cd98447837f75bd074b8d428588340fdd2196ae2a6f730a9a64`)
tem exatamente estas chaves top-level: `blocks`,
`max_dispatch_threads`, `max_intermediate_size`, `model_name`,
`source_commit`, `tensors`, `topo_order`, `total_weights_size`,
`version_major`, `version_minor`, `version_patch`,
`weights_sha256`. São 157 tensores, cada um com `block_id`,
`dtype`, `is_input`, `is_intermediate`, `is_output`, `is_weight`,
`layout`, `name`, `offset`, `shape`, `size`; `dtype=float16` e
`layout=nchw` evidenciados. `weights.bin`: 147695410 bytes,
SHA-256
`836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4`.

Correção honesta: o loader do PR #144 esperava `version`,
`block_count` e `total_size` — schema inventado que falharia no
arquivo real, e o total `147675136` não era evidenciado. Removido.
O valor de `total_weights_size` ainda não foi emitido pela
discovery: ele é lido do manifesto e conferido contra o
`weights.bin` quando presente (tem de caber no arquivo; slices de
peso dentro dele e sem overlap). Nenhum total é fixado no código.

## Implementado

- Loader fail-closed no schema real (`ceded_neural.*`): versão
  major/minor/patch, `source_commit`, `max_*`, `blocks[]` com
  campos declarados preservados verbatim (id/op/type/inputs/
  outputs/attrs genéricos, sem inventar), `topo_order` validado
  como permutação exata dos ids de bloco, tensor só referencia
  bloco existente, flags consistentes (peso não é ativação; todo
  tensor tem papel), chaves fora do schema recusadas, perfil
  67 blocos/157 tensores/`weights_sha256` e tamanho+SHA do
  `weights.bin` conferidos contra a evidência acima.
- `tools/reference_dump_route.py semantics_probe`/`discover`
  emite o metadata de grafo completo e limitado: `blocks`
  verbatim, `topo_order` (+ se é permutação dos ids),
  `source_commit`, versão, totais, `max_*` e a lista de tensores
  (name/block_id/shape/offset/size/flags/dtype/layout), sem
  payload e sem truncar shapes a 16 valores. Todo teto que morde
  é reportado com flag `*_truncated`.
- Referência CPU da transição evidenciada no grafo pinado:
  GEMM 2c→c f16, nearest 2×, `+skip*scale` FMA f16, E4M3,
  token-major NHWC. Custo medido no teste host.
- Staging do par cedido (`tools/stage_audited_export.py`): o
  workflow `nr-stage-audited-export` falhou na run 49036278090
  porque só procurava o stage packed-v1 em roots
  `original`/`originals` inexistentes (0 candidatos, nada enviado).
  Agora o auto-locate acha `models/test/manifest.json` +
  `weights.bin`, valida schema real + tamanho/SHA dos pesos contra
  o pin evidenciado e o `weights_sha256` declarado (lista de 4
  uint64 big-endian; run 49037045959 declarou as palavras que
  decodificam exato pro pin), e envia os
  dois como unidade para
  `/data/GoldHEN/ps4_neural_engine_dlszika_weights.bin` e
  `/data/GoldHEN/ps4_neural_engine_dlszika_manifest.json`
  (temp + readback hash + backup + rollback dos dois; manifesto
  por último). O caminho packed-v1 e seu gate no plugin seguem
  intactos e separados; nenhum peso vai pro repo público.

## O que a próxima discovery pode provar

Rodando `discover` de novo (workflow `nr-reference-dump-route`,
dispatch manual), o artefato passa a trazer `blocks[]` e
`topo_order[]` reais. Se os blocos declararem op/type e
inputs/outputs, tipo de operação por bloco e ordem do grafo
deixam de ser bloqueio e viram dado declarado conferível
(permutação, referências, nomes). Se não declararem, o artefato
mostra isso explicitamente em vez de parecer ausência.

## Bloqueios restantes (só o não declarado)

Até essa emissão, segue não provado — e
`ceded_semantics_complete()` segue `false`, sem dispatch neural
ligado por este trabalho:

- conteúdo real de `blocks[]`/`topo_order[]` (op por bloco e
  ordem dependem do que estiver declarado lá);
- ativação por bloco, pré/pós-processamento e onde fica o
  `transitionScale`, se não estiverem nos attrs dos blocos;
- ordem interna dos pesos dentro de cada slice;
- valor de `total_weights_size` e dos `max_*` (lidos e validados
  pelo loader, mas ainda não emitidos como evidência).

Sem isso, DLSZIKA não pode ser declarado funcionando no PS4 Pro.
