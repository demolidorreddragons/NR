# Método de hook do controle (pad) — pesquisa e escolha

Ordem de Deniz (2026-12-13 22:42 -03): hooks do controle só
ativam ao apertar Cima+X (abrir o menu in-game) e desativam
no Exit (fechar o menu). Nada instalado no load/registration.

## Por que detour no export crashou a 0.22

`scePadRead`/`scePadReadState` resolvidos por dlsym são
thunks de importação `jmp [rip+disp32]` (FF 25), 16 bytes um
do outro. O detour do SDK copia o prólogo pro stub sem
relocar o deslocamento RIP-relativo; `HOOK_CONTINUE` saltou
por ponteiro lido da vizinhança do stub: SIGSEGV no God of
War Ragnarök (klog run 49192250179). Ativar só no Cima+X não
conserta o trampolim — detour no thunk é proibido aqui.

NIDs: `scePadReadState` = `YndgXqQVV7c`,
`scePadRead` = `q1cHNfGycLI` (shadPS4 pad.cpp; Ghost-VR).

## Métodos provados pesquisados

1. **GOT por NID a partir de payload externo**
   (AstroBotVR2/Ghost-VR, theghostonline): payload residente
   lê as relocações de importação do eboot no objeto dynlib
   do kernel (dynsec +0x28 symtab, +0x38 strtab, +0x48
   jmprel), aponta o GOT slot de cada NID hookado pro agente
   salvando o orig, e re-aponta slots que um module load
   re-ligou. Exige ptrace/kernel-level de fora do processo —
   não é o nosso caso: o plugin GoldHEN já roda dentro do
   título.
   Fontes:
   https://theghostonline.dev/theghostonline/AstroBotVR2/src/tag/v1.1.0/payload/main.c
   https://theghostonline.dev/mtp/AstroBotVR2/src/tag/v1.1.10-2400-buzz1/docs/HOW-IT-WORKS.md
   https://theghostonline.dev/theghostonline/Ghost-VR/src/commit/ecf4fcba3f76466c97c0be83510a48f9fff07777/ps4/payload/main.c
2. **GOT slot scan por valor, de dentro do processo**
   (aniketoshen kbm agent): o agente encontra os endereços
   de `scePadReadState`/`scePadRead` no libScePad, varre os
   segmentos não-executáveis do módulo principal e de todos
   os módulos carregados atrás de import slots contendo
   esses endereços, torna cada slot gravável e troca pelo
   hook com um store atômico. O hook chama a função real
   primeiro e depois mescla/suprime.
   Fonte:
   https://git.etawen.dev/earthonion/aniketoshen/src/commit/7a27449180a84467402eb77af9215228582e9ded/docs/kbm.md
3. **Detour no alvo real resolvido do thunk**, só com
   prólogo classificado seguro: viável, mas o prólogo real
   do alvo nunca foi visto neste aparelho e o classificador
   só cobre a primeira instrução. Mais risco que o GOT.

## Escolha implementada na 0.23 (método 2)

- Nada instalado no `plugin_load`/registration:
  log `pad_hooks active=0 menu_closed`.
- Na transição menu fechado→aberto (Cima+X): resolve os
  exports, enumera módulos (`sceKernelGetModuleList` +
  `sceKernelGetModuleInfo`, layout OpenOrbis 0x160),
  varre segmentos não-executáveis de todos os módulos
  exceto o nosso PRX, e troca cada slot encontrado pelo
  hook com store atômico após `sceKernelMprotect` RW na
  página (restaurando R depois), salvando o orig.
  Log `pad_hooks active=1 slots=N`.
- Na transição aberto→fechado (Exit/Círculo/Cima+X):
  restaura o orig em todos os slots.
  Log `pad_hooks active=0 restored=N/N`.
- Fail-closed: resolução/lista/scan/mprotect falhou ou
  slots fora de 1..64 → restaura o que já trocou, log
  `pad_hooks active=0 reason=...`, menu navega por poll e
  o jogo vê todo o input, como na 0.21. O jogo abre sempre.
- O hook chama o orig salvo (o thunk real), depois aplica
  a supressão de `pad_suppress.h`; a thread de input do
  plugin é isenta por identidade.
- Scan puro host-testado em `tests/test_pad_got_hook.cpp`
  (`platform/ps4/goldhen/plugin/pad_got_hook.h`).

## Limite honesto

Sem prova no console ainda: se os slots do título seguram
o endereço do thunk (esperado) ou do alvo resolvido, e se
`sceKernelMprotect` aceita as páginas GOT neste firmware,
só o klog da 0.23 diz (`pad_hooks active=1 slots=N` ou o
`reason=` do fail-closed). Supressão não é declarada até
Deniz navegar no menu sem o jogo reagir.
