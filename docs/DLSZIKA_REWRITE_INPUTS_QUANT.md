# DLSZIKA — reescrita Jaguar/GCN, entradas e quantização (frentes 2/3/5)

Complementa o PR #151 (grafo provado de 106 blocos, loader e kernels de
referência em `ceded_neural.*`) sem duplicá-lo: este trabalho vive em
`platform/ps4/gcn8/host/dlszika_rewrite.*` + `tests/test_dlszika_rewrite.cpp`,
não toca nos arquivos do #151 e **não liga dispatch**. Nada deployado,
nenhum peso real no repo.

Base evidenciada: 106 blocos (topo 0..105) =
Input1/Conv64/Attention16/Linear16/LayerNorm8/Output1, entrada
1920×1080 cor+profundidade+movimento, saída 3840×2160, 157 tensores
f16 NCHW.

## 2) Reescrita sem simplificar a matemática

Conv/Linear/Input/Output (82 blocos) são nativos. Attention (16) e
LayerNorm (8) não têm primitiva única no Jaguar/GCN e são decompostos
em GEMM, redução em árvore (wave/LDS), exp/rsqrt (SFU) e elementwise —
`rewrite_plan()` enumera os passos com a fórmula exata de cada um.

- **LayerNorm**: `y=(x−mean)/sqrt(var+eps)·γ+β`, var com 1/N. Redução
  em árvore pareada (determinística; difere da soma sequencial só em
  ordem de redução). Erro vs referência ingênua f64 no teste host:
  `max_err=1.79e-07` (n=257, fixture sintética).
- **Attention**: online-softmax em tiles de chave — nunca materializa
  a matriz seq×seq (memória GCN); max-subtraction e reescala por
  `exp(m_old−m_new)` são identidades exatas do softmax, não
  aproximação. Erro vs ingênuo f64: `max_err=1.49e-08` (seq=37, d=16,
  tiles 1/5/64). `scale` é parâmetro do chamador: o grafo não declara,
  não inventamos `1/sqrt(d)`. Sem máscara suposta: se o bloco real
  tiver máscara, ela entra como parâmetro quando declarada.

## 3) Entradas cor + profundidade + movimento

Desenho ligado ao grafo: um tensor f16 NCHW `[1][6][1080][1920]`
(3 cor + 1 profundidade + 2 movimento), única forma compatível com o
evidenciado. **Ordem de canais e normalização não estão declaradas**
(attrs vazios no #151), então `InputLayout` é obrigatório e
`pack_inputs()` recusa layout não declarado (`layout_undeclared`) —
fail-closed em vez de chutar. Opções explícitas: ordem
cor-depth-motion ou cor-motion-depth; cor `[0,1]` ou `[-1,1]`;
movimento em pixels ou normalizado por (largura, altura).
Profundidade é só passthrough: converter linear↔inversa exige near/far
declarados, que não existem na evidência. Dimensões diferentes de
1920×1080, stride curto, valor não finito e cor fora de `[0,1]` são
erro (sem clamp silencioso). `history_valid`/`frame_index` marcam
primeiro frame/corte de cena para o uso temporal futuro.
`input_stats()` emite min/max/média por canal para conferência em log.

## 5) Quantização com erro medido, sem inventar peso

`measure_quant_error()` mede de verdade (max_abs, RMSE, SNR dB,
cosseno) sobre dados do chamador; `recommend_scheme()` só recomenda
int8-por-canal/E4M3 se o SNR **medido** passar do limiar declarado
pelo chamador — sem limiar, mantém f16. Nenhum peso real foi usado:
os números abaixo são de **fixtures sintéticas rotuladas** (LCG,
8×1024, uniforme ±0,5; variante com outlier 50,0):

| fixture sintética | esquema | max_abs | RMSE | SNR |
|---|---|---|---|---|
| uniforme | f16 | 0,000122 | 5,32e-05 | 74,64 dB |
| uniforme | int8/canal | 0,00197 | 0,00114 | 48,03 dB |
| uniforme | E4M3 | 0,0156 | 0,00683 | 32,47 dB |
| com outlier | int8/canal | 0,197 | 0,0375 | 24,41 dB |
| com outlier | E4M3 | 2,0 | 0,0231 | 28,60 dB |

Leitura honesta: int8/canal é o melhor candidato em distribuição
bem-comportada, mas um único outlier derruba o SNR para 24,4 dB —
por isso a decisão é por tensor, com erro medido nos pesos reais
quando eles forem lidos no console/PC do dono, nunca a partir destas
fixtures. E4M3 degrada menos com outlier (faixa dinâmica), pior sem.

## Bloqueios que continuam (não declarados na evidência)

Attrs dos blocos (ativação, shapes, máscara/escala do Attention, eps
do LayerNorm), ordem de canais/normalização das entradas, ordem
interna dos pesos, pré/pós-processamento e `transitionScale`. Até
isso ser declarado, dispatch segue desligado e nada aqui é afirmado
como funcionando no PS4 Pro.
