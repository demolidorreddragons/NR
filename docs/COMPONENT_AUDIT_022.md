# Auditoria de componentes — DLSZIKA experimental 0.22

Ordem de Deniz em 2026-12-13 22:31 -03, após a 0.22 instalada:
menu do app lento/layout errado e jogo que não abriu. Auditoria
linha por linha em 7 frentes, correções locais na branch
`fix/app-menu-fast-separate`. Nada aqui é prova no console:
host/CI e tela são coisas separadas.

## Causa raiz do jogo não abrir

Os detours novos de pad (`scePadRead`/`scePadReadState`) foram
instalados sobre thunks de importação `jmp [rip+disp32]` do
libScePad (exports a 16 bytes um do outro no klog run
49192250179). O detour copia o prólogo para o stub sem relocar
o deslocamento RIP-relativo; `HOOK_CONTINUE` saltou por ponteiro
lido da vizinhança do stub: SIGSEGV `rip=0x200126df0`,
`rax=0x200128000` (StubPtr), God of War Ragnarök CUSA34384.
`plugin_load` em si retornou 0 e não mudou da 0.21 para a 0.22.

Correção fail-closed: nenhum detour de pad é instalado; só
diagnóstico read-only dos bytes/classe do prólogo no log
(`pad_hooks read=0 read_state=0 ... game_sees_all_input`).
Menu navega pelo poll próprio (8 ms), como na 0.21, e o jogo
vê todo o input enquanto o menu está aberto — supressão de
input NÃO está provada nem ativa. `plugin_load` nunca retorna
erro: falha desativa o NR, loga e deixa o jogo abrir.

## Tabela por componente

| Componente | Defeitos reais achados | Correção | Prova host | Falta no console |
|---|---|---|---|---|
| Plugin/boot | Detour sobre thunk (crash acima); `plugin_load` retornava -1 em falha | Detour desligado + diagnóstico; load fail-closed total | test_pad_suppress OK; stubs executados | Jogo abre; bytes `pad_export` no klog |
| Menu in-game + bolinha | Alpha composto errado (selecionada sobrescrevia painel); barrinha 03 invisível no claro; fonte em degraus; overflow de bounds/stride; blend truncando 10-bit p/ 8-bit; overlay parcial em buffer curto; layout score A8 com shifts 10-bit | Source-over premultiplicado; trilho cinza visível; fonte proporcional; bounds overflow-safe; blend nativo; all-or-nothing | test_fps_bubble_raster + test_display_overlay OK, ASan/UBSan | Menu esquerda + bolinha direita na tela, custo draw no PS4 |
| Menu do app | Redraw completo todo frame + pad 1x/frame (lentidão); tema salvo Carbon Pro escondia Minimal White; vazamento de handle/memória; pad morto nunca recuperava; Cross de lançamento confirmava 1ª linha; save falho tela mentia; flip recusado re-rasterizava | App separado 1080p dirty-only, poll 8 ms, repeat 350/80, migração V10 p/ Minimal White, teardown único, seed de input, snapshot em save falho | test_menu_input OK; syntax-check menu_app | Latência real, geometria pane, Exit sem CE-34878 |
| Neural próprio + shader | MLP quase nulo em A8 (sat/diff sem normalizar profundidade); overflow mx/vibrance; blob embutido pré-MLP passava nos gates; executor cedido com overflow de shape, NaN ok, alias corrompia | depth_shift nos 3 espelhos; clamps; gates barram blob velho nomeando refresh; executor fail-closed | ctest neural 7/7, sweep 586.080 px 0 mismatch | Refresh do blob do artefato CI (gate barra app até lá), efeito visível, submit order |
| Frame Generator | DONE sem registro de flips; coerência com amostras zero; par com mesmo buffer; burst como cadência; geometria não qualificada; 60 fps queimando calibração; own-flip overflow/relabel/proof eterna; câmera NaN confiante; superfície gerada errada | Proof exige submit registrado e generation atual; fail-closed em todos; gate sem substring em comentário | ctest FG 15/15, gate ok | Stage1/coerência/custo/apresentação reais no console; pending==0 não relaxado |
| Config | effects_enabled ignorado no resolve; plain de corrupt ligava neural; title_keys duplicados; changed contra universal; valores inválidos exibidos; estado de menu impossível | Gate master no resolve; plain OFF; duplicado insano; changed efetivo; "Invalid"; validação completa | test_render_config_menu OK + ASan/UBSan | Migração V9→V10 com arquivo real, abas Default/Per-game |
| Build/PKG/installer | PKG↔APP_VER desacoplados; log de versão sem trava; PRX extraído sem hash; chmod ignorado (classe 0.20: PRX 0644, Loaded 0); backup 0644; gate cobrando tema antigo | Acoplamento exato 023↔01.18; SHA-256 do extraído; chmod fail-closed; backup 0755; gate Minimal White | gates + testes de contrato OK | Bump 0.23 conjunto; stage automático sem perguntar (workflow, decidir antes do merge) |

## Testes da integração

- ctest (alvos compiláveis no host): 58/58 verdes; alvo
  `test_gcn8_neural_inference` não compila no host sem headers
  Orbis (limitação pré-existente, CI cobre).
- `tools/tests`: 124 testes OK.
- Gates: FG ok; own-neural e shader-visible **recusam gerar
  app** nomeando o blob `image_enhance` velho — bloqueio
  correto pela regra do gate até o refresh do artefato CI
  (`tools/embed_shader_binaries.py`), que também remede o
  tamanho GCN com `depth_shift` (teto ~1016 B).
- Contratos component_status/menu_install atualizados para os
  tokens honestos novos (poll-only, sem supressão).

## O que falta para a 0.23

1. ~~Refresh do blob~~ feito na 0.23: pipeline idêntico ao
   CI local, 20/20 .sb PASS, image_enhance 940 B, outros 19
   blobs idênticos; gates own/shader/FG verdes.
2. ~~Bump conjunto~~ feito: PKG 023 + APP_VER 01.18 + log
   do menu + pins; hook de pad por GOT só com menu aberto
   (docs/PAD_HOOK_METHOD.md).
3. Decidir o stage automático pós-merge (transfere sem
   perguntar; regra de Deniz é perguntar antes).
4. CI verde no head final, autorização de Deniz, transferência
   com readback, e prova na tela: jogo abre, app Minimal White
   rápido, menu in-game, bolinha, neural/FG — nessa ordem.
