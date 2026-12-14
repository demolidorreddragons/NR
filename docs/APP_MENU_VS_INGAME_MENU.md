# Menu do app ≠ menu in-game

São duas superfícies diferentes. Compartilham só modelo de
configuração, fonte e paleta; loop, pacing e composição são
separados. Misturar os dois foi a causa do menu do app lento
e fora do layout combinado na 0.22 (foto de Deniz,
2026-12-13 22:27 -03).

## Menu do app (bandeja)

- Superfície própria VideoOut do app, buffer **1920×1080**
  (nunca maior: buffer 4K quadruplica cada fill/raster da CPU
  em memória direta WC). Apps homebrew PS4 registram buffer
  pane 1920×1080 com double buffering e flip vsync
  ([ps4-hamachi / Orbis OS APIs](https://deepwiki.com/sleirsgoevy/ps4-hamachi/7.2-orbis-os-apis)).
- Tela: backdrop opaco próprio + card Minimal White
  652×950 à esquerda, abas Default/Per-game
  (`render_app_menu_rasterize`).
- **Dirty-only:** redesenha e dá flip só quando o estado
  muda (cursor, valor, aba, tema). Ocioso não desenha nada.
- **Input independente do flip:** polling `scePadReadState`
  a cada ~8 ms; aperto age na hora; direcional segurado
  repete após 350 ms e depois a cada 80 ms (padrões comuns
  de menu: 0,35 s + 0,1 s em
  [YAGE Input](https://yage.dev/guides/input/); Unity usa
  0,5 s + 0,1 s, ver
  [crcbl-input repeat](https://docs.rs/crcbl-input/0.6.0/src/crcbl_input/repeat.rs.html);
  menus de cheat usam 0,4 s + 0,07 s, ver
  [ConsoleDeck](https://wiki.teufel-engineering.com/en/ConsoleDeck/documentation)).
  Confirmar/voltar/abas nunca repetem.

## Menu in-game (overlay)

- Painel translúcido à esquerda sobre o frame do jogo,
  bolinha de FPS à direita, Cima+X abre e assume o controle
  (input do título suprimido enquanto aberto).
- Staging do tamanho do painel
  (`render_menu_rasterize_panel`), sem backdrop, composto
  sobre o buffer do jogo no flip dele. O loop é o do jogo,
  não o do app.

## Causa raiz da lentidão na 0.22

O loop do app preenchia o frame inteiro e re-rasterizava o
menu completo (texto antialiasado por coverage) em memória
direta WC **a cada frame**, paced pelo evento de flip
(timeout de 50 ms), amostrando o pad uma vez por esse frame
pesado e sem auto-repeat. Frame pesado virava latência de
input: toque curto entre amostras se perdia e segurar não
repetia. Medição host (CPU rápida, RAM normal):
fill+raster 6,7 ms/frame em 1080p e 15,0 ms em 2160p —
no Jaguar do PS4 escrevendo em memória WC, muito mais.
Depois: ocioso = 0 ms (dirty-only), redraw só na mudança,
poll de 8 ms.
