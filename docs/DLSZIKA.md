# DLSZIKA — neural cedido, alvo PS4 Pro

Nome dado por Deniz em 2026-12-12. A rota externa está morta e não é
necessária: discovery provou sem GPU externa no PC, NGX black-box,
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
  106 blocos/157 tensores/`weights_sha256` e tamanho+SHA do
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

## Grafo real provado (discovery 2026-12-12, artefato lido)

Manifesto reconstruído do artefato `nr-reference-dump-discovery`
carrega no loader com perfil exigido (`err=none`): **106 blocos**
(não 67), `topo_order` 0..105, `source_commit 9d08f41` casa o
grafo pinado, modelo `DLSS-NR` 310.8.3, ops Input×1, Conv×64,
Attention×16, Linear×16, LayerNorm×8, Output×1. Entradas
`input_color` [1,3,1080,1920], `input_depth` [1,1,1080,1920],
`input_motion_vectors` [1,2,1080,1920]; saída `output_color`
[1,3,2160,3840]; 157 tensores f16 NCHW (153 pesos flat, 3
entradas, 1 saída). `weights_sha256` é array de 4 uint64 cujo
hex big-endian é o SHA do `weights.bin`. `total_weights_size`
147689898 = soma exata dos payloads; offsets são coordenadas
de stream com header por tensor, extent 147695434 — 24 bytes
além do arquivo (147695410). Layout de slice não provado.

Correções do loader nesta rodada: `block_id`/`name`/`op_type`/
`attrs` reais (antes `id`/`op` inventados), sha array, tensor
`block_id` assinado (-1 entradas, 71 saída, dono 0..70 nos
pesos), perfil 106, soma de payload = total, slices sem
overlap, fit slice×arquivo reportado sem falhar o load.

Implementado também: kernels CPU de referência Linear,
LayerNorm, Attention (scaled dot-product) e Conv2d NCHW,
parametrizados e testados com matemática sintética rotulada;
plano de grafo (`ceded_graph_plan`) percorre `topo_order`,
conta ops e falha fechado em op desconhecida. Log do plugin:
`dlszika=graph106_plan_gated_dispatch_off`.

Bloqueios restantes, sem chute: `attrs` vazios em 106/106
(sem kernel/stride/heads/eps/ativação declarados),
inputs/outputs dos blocos nomeiam tensores de peso (sem wiring
de ativação nem shapes intermediárias), ordem interna dos
pesos flat, layout de slice (extent arquivo+24),
pré/pós-processamento e `transitionScale`. Dispatch GCN8
segue gated (`dispatch_allowed=false`) até isso ser provado;
DLSZIKA ainda não é declarado funcionando no PS4 Pro.

Wiring derivado do provado (`ceded_wiring_plan`): nós em
`topo_order`, nomes inputs/outputs resolvidos contra os 157
tensores declarados — 310 referências de tensor mais 1
referência de bloco (entrada `block70` do `output_block`,
nome do nó id 104 no manifesto real: aresta de ativação
final resolvida, não referência perdida), 0 não resolvidas,
153 referências de peso únicas por nó. Blockers
exatos por op: Conv = attrs vazios + geometria de kernel +
shape/fonte de ativação + ordem interna do peso;
Attention/Linear/LayerNorm = attrs vazios + shape/fonte de
ativação + ordem interna; Input/Output = pré/pós (+ fonte/
shape de ativação no Output).
Log: `dlszika_wiring blocks=106 resolved=311 unresolved=0
weight_refs=153 block_refs=1 dispatch=0`. Dispatch segue gated.

## Layout de registro derivado (2026-12-13)

Encadeando só evidência já no repo: o manifesto declara
`source_commit 9d08f41`, o grafo de referência pinado cujas
fórmulas casam nome+tamanho dos 153 registros packed
(`DLSSNR_310_8_3_LAYOUT_AUDIT.md`); os totais evidenciados dão
`147689898 − 147683778 = 6120 = 153×40` e
`147695410 − 147689898 = 5512`. As fórmulas de tamanho já
portadas (`packed_reference_layout_sizes`) nomeiam os offsets
internos, então `ceded_record_layout()` particiona cada
registro em segmentos nomeados em coordenadas de referência
(ffn_weights_a/ffn_weights_b/pad/ffn_skip/qkv/relative/
attn_scale/projection/
attention_skip/cauda; transições 48/56/62/66 ganham
`transition_projection` e `transition_scale`), com partição
contígua e soma exata provadas em teste para os 153 registros.
Os tamanhos fatoram exatos como matrizes a 1 byte/elemento
(qkv=3c², projection=c², transição=2c²) e vetores a
2 bytes/elemento (ffn_skip/attention_skip/transition_scale
=c×2, ou seja `transitionScale` é vetor por canal de c f16,
não escalar — `ceded_transition_reference_per_channel()`
prova equivalência com a forma escalar quando os scales são
iguais); a leitura f16 uniforme não fatora (qkv daria 1,5c²
elementos). `block70.layer0.blend_scale` (2 B = 1 f16) é o
escalar de blend do pós-processamento, localizado por
nome+tamanho; o uso dele segue não provado.

`ceded_derive()` roda sobre o manifesto carregado e reporta,
sem chutar: delta por registro vs referência (esperado +40 em
153/153 se a leitura de header por registro estiver certa),
dono do nome vs `block_id`, contiguidade/gaps dos slices
declarados e referências que
casam nome de bloco em vez de tensor (a entrada `block70` do
`output_block` vira aresta de ativação derivada se o nó tiver
esse nome). Log: `dlszika_derive weights=… ref=… plus40=…
other=… contiguous=… block_refs=… unresolved=… dispatch=0`.

Blockers refinados (dispatch segue gated, nada deployado):
posição dos 40 B por registro no container cedido
(prefixo/sufixo/intercalado), ordem/dtype dentro de cada
segmento, fonte de ativação entre nós além de topo/nomes,
função de ativação/attrs (vazios), pré/pós-processamento e
dims espaciais por bloco. Fechar o primeiro exige ler o
manifesto real com `ceded_derive()` (delta/gaps/primeiro
offset) e, para a ordem interna, payload ou vetores de
fronteira — nenhum peso foi copiado para o repo.

## Framing do container medido no manifesto real (2026-12-13)

Conferindo o artefato da discovery (grafo completo, sem
truncamento) contra as fórmulas: `size = referência + 40` em
**153/153** registros; slices em ordem lexicográfica de nome;
primeiro offset **67**; 152 gaps entre slices, cada um
exatamente `16 + len(nome do próximo tensor)` (142×36, 9×35,
1×42; soma dos gaps + 67 = 5536); extent declarado
147695434 = `weights.bin` + 24. `ceded_derive()` agora valida
esse framing (`framing=152/152 lex=1 first_offset=67`) e
reporta `owner_mismatch=1` real: `block70.layer0.blend_scale`
declara `block_id=0` (nó `block-1`, Conv, consome o
blend_scale), não o dono 70 do nome. Isso prova a aritmética
do framing, **não** o conteúdo dos gaps, a posição dos +40 B
dentro de cada slice, nem por que o extent passa 24 B do
arquivo — fechar isso exige payload: comparar cada slice
(removidos os 40 B candidatos prefixo/sufixo) por hash contra
o registro packed auditado, na máquina do dono, emitindo só
vereditos. A geometria das quatro transições
(`ceded_transition_geometry`, condicional ao grafo pinado
`9d08f41`) fixa dims espaciais/skips só de 48/56/62/66; attrs
seguem vazios, ativação/wiring/pré-pós/ordem interna seguem
não declarados e o dispatch segue gated.

## Gate de perfil exato e log honesto (2026-12-13)

`load_ceded_model(..., require_ceded_profile=true)` não aceita
mais só as contagens: exige o grafo medido na discovery —
ops Input/Conv×64/Attention×16/Linear×16/LayerNorm×8/Output,
`attrs` vazios em 106/106, `topo_order` 0..105, nó 104
`block70` alimentando `output_block`, as 3 entradas e a saída
com nomes/shapes/`block_id` evidenciados e o framing do
container (lexicográfico, primeiro offset 67, gaps
`16 + len(nome)`, 153/153 registros em referência+40, extent
147695434, único `owner_mismatch` do `blend_scale`). Um
manifesto com 106 blocos/157 tensores arbitrários somando o
mesmo total agora é `profile_mismatch`, não "verificado".
Isso continua sem provar wiring de ativação, attrs,
pré/pós nem ordem interna: dispatch segue gated.

No plugin, a linha `dlszika_wiring ...` é derivada no host do
manifesto pinado, não medida no console: ela agora sai junto
do `component_status` (load/toggle/flip, então aparece na
captura de gameplay) rotulada `host_pinned_manifest=1
source=...`, em vez de uma linha só no load que predatava
toda captura de klog e parecia medição do aparelho.

## Semântica de dispatch: derivação 0.22 e gate de geração do app

Derivando só do manifesto/pesos/framing evidenciados, sem
inventar: provado está `topo_order` 0..105, op por bloco
(Input/Conv×64/Attention×16/Linear×16/LayerNorm×8/Output),
shapes de entrada/saída, identidade dos 153 pesos, aritmética
do framing (lexicográfico, primeiro offset 67, gaps
`16 + len(nome)`, referência+40 em 153/153, extent arquivo+24),
tamanhos de segmento em coordenadas de referência,
`transition_scale` como vetor por canal e `blend_scale` de
2 B. Isso não fecha nenhuma chamada do executor
(`dlszika_executor`) para o grafo cedido: cada nó precisaria
de fonte/shape de ativação, attrs e pesos decodificados, e
nenhum dos três é declarado. Bloqueadores exatos, nomeados em
`ceded_dispatch_blocker_names()` (fonte única):

- `activation_wiring_undeclared` — inputs/outputs nomeiam
  tensores de peso, não a ativação anterior (única aresta:
  `block70` → `output_block`); 157 = 153 pesos + 3 entradas +
  1 saída, zero intermediários declarados.
- `activation_shapes_undeclared` — sem shapes intermediárias;
  só entrada/saída e a geometria condicional das transições
  48/56/62/66.
- `attrs_empty_106_of_106` — sem kernel/stride/pad/groups do
  Conv, heads/scale/máscara do Attention, transposição/bias
  do Linear, eps/eixo/afinidade do LayerNorm, nem função de
  ativação ou onde ela entra.
- `weight_internal_order_unproven` — shapes de peso flat
  `[(referência+40)/2]`; ordem/dtype/escala dentro de cada
  segmento não provados (matrizes fatoram a 1 B/elemento,
  manifesto declara `float16`: contradição aberta).
- `record_framing_payload_unproven` — posição dos +40 B por
  registro, conteúdo dos gaps e dos 67 B iniciais e o extent
  arquivo+24 não provados: nem extrair os bytes do peso é
  confiável ainda.
- `pre_post_process_undeclared` — ordem/normalização dos
  canais cor/profundidade/movimento, histórico e fórmula de
  blend da saída (uso do `blend_scale`) não declarados.
- `boundary_vectors_unpinned` — sem vetores numéricos
  esperado/candidato pinados para validar qualquer wiring.

Regra de Deniz (2026-12-13): nada travado em gate passa sem
corrigir antes de gerar o app. Logo
`tools/dlszika_dispatch_gate.py` lê a lista canônica e a
máscara de `ceded_neural.cpp` (fail-closed em parse ou
inconsistência, sem bypass) e `tools/build_pkg.sh` o executa
antes de qualquer staging: enquanto houver bloqueador, a
geração do PKG é recusada nomeando cada um. Limpar um
bloqueador exige evidência nova (payload/vetores de fronteira
na máquina do dono, emitindo só vereditos) e remover o nome na
mesma mudança; dispatch segue `dispatch=0` até lá.

## Discovery de semântica sem boundary vectors (2026-12-13)

`tools/dlszika_semantics_discovery.py` roda somente leitura na
máquina do dono (workflow manual
`nr-dlszika-semantics-discovery.yml`, runner `ps4-lan`,
confirmação `DISCOVER-DLSZIKA-SEMANTICS`): lê manifesto/pesos e,
opcionalmente, strings da DLL (nunca carrega/executa), emitindo só
contagens, hashes e vereditos — nenhum peso/DLL sai da máquina.
Sem boundary vectors e sem export auditado, a derivação possível é
estrutural: para cada shift candidato do payload (0..40 dentro do
registro referência+40), pontua os segmentos de padding zero
conhecidos do layout de referência, finitude dos segmentos f16 e
códigos NaN E4M3 nas matrizes; também confere se os gaps do
framing carregam o nome do próximo tensor. Shift só é derivado com
pads exatamente zero e unicidade; caso contrário
`record_framing_payload_unproven` permanece. Mesmo com shift
provado, wiring/shapes de ativação, attrs, ordem interna,
pré/pós e boundary vectors seguem bloqueadores nomeados:
`dispatch_allowed=false`, `app_generation_allowed=false` e o gate
de geração do app continua recusando PKG. A saída v1 também deriva do manifesto (sem inventar): contagem
de ops, arestas de entrada por tipo (peso/IO/não declarada),
arestas de ativação declaradas, tensores intermediários, shapes
IO, kinds de shape de peso, attrs não vazios, margem do shift
(pads/f16/f32/E4M3) e presença de chaves de vetores. Ordem
interna só é corroborada por estatística de segmentos, nunca
provada por ela. Discovery ainda não executada no runner nesta
rodada (sem merge/transferência): subir o workflow pela web e
disparar `DISCOVER-DLSZIKA-SEMANTICS` é o próximo passo.

## Discovery v2: delta de framing vs shift (2026-12-15)

Auditoria da v1: a sonda de shift assumia `delta=0` (offsets
declarados = posições no arquivo), mas o extent declarado é
arquivo+24 — se os offsets forem coordenadas de stream, toda
janela de payload erra pelo delta e os pads nunca zeram
(falso "unproven"). Aritmética derivável sem payload: primeiro
offset 67 = 32 + 16 + len(`block0.layer0.layer`)=19, ou seja
cabe um header de arquivo de 32 B + campo de 16 B + nome, no
mesmo padrão dos gaps; último registro lexicográfico é
`block9.layer0.layer`. Pads sozinhos só identificam
`displacement = delta + shift` (janela = offset+displacement);
o nome no gap identifica o delta, porque a posição do gap só
depende dele — mas deslizar a janela até 16 B mantém todo nome
dentro do gap, então candidatos de delta formam um intervalo e
só os 16 B restantes (match exato com size/offset/end declarado
ou tudo zero, em todos os gaps, num único candidato) desempatam.

`tools/dlszika_semantics_discovery.py` v2 (somente leitura,
vereditos/contagens/hashes, nenhum peso/DLL sai da máquina):
segmentos ganham a cauda exata do registro (pad de 16 B;
downsample 4/8/14/22 como e4m3), partição exata nos 44
registros fused/transition elegíveis, 1952 B de pad conhecidos;
varredura de delta -80..+16 com posição do nome por gap, probe
dos 16 B de campo contra valores declarados, classificação
header/trailer (posição do primeiro nome, contagens), varredura
de displacement -80..+56 com pads exatos por registro e
histograma por registro (detecta header intercalado: registro
sem displacement exato), e presença dos nomes de tensores do
manifesto nas strings da DLL (contagem agregada). Derivação
fail-closed: `payload_shift` só é derivado com delta E
displacement exatos/únicos e `0<=displacement-delta<=40`;
displacement exato sem delta é progresso parcial reportado e
`record_framing_payload_unproven` permanece — nenhum bloqueador
foi removido ou relaxado por esta mudança, dispatch e geração
de app seguem gated. Testes sintéticos cobrem shift prefixo/
sufixo, delta de stream -24 separado do shift (extent=arquivo+24
reproduzido), pads exatos sem nome no gap não derivando shift,
campos do gap/header e nomes na DLL.

Próxima aquisição de evidência (máquina do dono, read-only):
disparar o workflow manual `nr-dlszika-semantics-discovery.yml`
(runner `ps4-lan`, confirmação `DISCOVER-DLSZIKA-SEMANTICS`)
com esta v2; o artefato JSON decide: delta derivado ou intervalo
de candidatos, displacement, shift, campos do gap e presença de
nomes na DLL. Se delta+shift derivarem, o próximo passo é hash
por registro do payload extraído contra o registro packed
auditado (vereditos apenas) para fechar ordem interna; wiring/
shapes de ativação, attrs, pré/pós e boundary vectors seguem
exigindo evidência própria (strings/exports da DLL ou vetores
pinados), não deriváveis do manifesto/pesos sozinhos.
