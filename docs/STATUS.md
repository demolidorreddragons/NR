# NR / DLSZIKA — Estado real (atualizado 2026-12-15)

> Regra de Deniz (2026-12-14): **CADA MUDANÇA exige alteração e registro
> nesta documentação no git.** Nenhuma versão/PR fecha sem atualizar este
> arquivo (e o doc específico da versão). "Feito" sem registro = não feito.
> Log não é tela; host não é console; gated não é funcionando.

## Versões recentes
| Versão | Estado | Evidência |
|---|---|---|
| 0.24 (PR #201) | Mergeada/transferida; app ok, in-game parcial/piscando, sem bolinha | Tela de Deniz + klog 49315662666 |
| 0.25 (PR #202) | Freeze/CE-34878-0 no Cima+X | Foto + coredump CUSA34384_1797283524 |
| 0.26 (PR #203) | Menu/bolinha não abriram (gate de frescor) | klog 49419387392 drawn=0 |
| 0.27 (PR #204) | Menu/bolinha não abriram (custo envenenado 311ms + latch) | klog 49430532311 written=0 |
| 0.28 (PR #205) | Mergeada na main, **sem prova no console** | main 2ed1986 |
| 0.29 (PR #216, substitui #215) | Mergeada na main bf746842; **sem prova no console**; transferência/instalação aguardando autorização de Deniz | main bf746842, docs/NR_4ITEMS.md |
| Docs caminhos/erros (PR #206) + status/regra doc (#209) + 5 itens (#210) + launch/screenshot (#214) | Mergeados na main | main 2ed1986 |
| RPI transfer workflow (PR #207/#208) | Na main; download corrigido; transferência pendente (console desligado em 2026-12-14) | main 09217a0 |

## Componentes: feito / provado / gated
| Componente | Feito | Provado no console | Falta/gated |
|---|---|---|---|
| Menu in-game (esquerda, translúcido, Minimal White, sem negrito, barrinha branco/cinza) | Sim | Parcial/piscando na 0.24; não abriu 0.26/0.27 | Prova estável 0.29 |
| Menu do app (Default/Por jogo/Temas, instantâneo) | Sim | App ok na 0.24 | Reteste 0.29 |
| Bolinha FPS (topo **direito**) | Sim | Redonda pequena (2026-12-13); não apareceu 0.23–0.27 | Prova legível 0.29 |
| Temperatura | `--` honesto | Sem sensor qualificado | sceThermal a qualificar |
| Adapter framebuffer genérico VideoOut (não por jogo) | Sim | Registro 3840x2160 GoW, pixels cur_ok/prev_ok | — |
| Custo/budget | 0.28+0.29: menu inteiro sempre, pacing medido degrada p/ opaco, nunca desabilita/fatia | Não | Prova 0.29 |
| Combo Cima+X + hook GOT (só no menu, Exit restaura) | Sim | Hook ativou, pad_suppressed subindo | Navegação sem jogo reagir |
| Klog verify (nr-klog-read, grep completo) | Sim | Usado 0.21–0.27 | Automatizar pós-install |
| Host tests/contratos/gates geração | Sim | CI verde PRs recentes | Mock GNM profundo |
| Neural próprio MLP + blend relevância 1x–10x | Sim | Não visível provado | Dispatch/display na tela |
| DLSZIKA cedido 106 blocos | Loader/grafo/pesos no console verificados | dispatch=0 | 7 blockers semântica |
| Frame Generator | Síntese/substitute/gates + stage-3 re-arm contínuo (só após DONE sintetizado provado, host) | Nenhum frame apresentado | Prova stage-1/2 no console; coerência/custo 4K/apresentação |
| Shader GCN8 image_enhance | Blob refresh 940B, PM4 validador corrigido | Submit visível não provado | Prova mismatches=0 |
| RPI automação (porta 12800) | Workflow transferência pronto | Não instalado/aberto no console | Transferir+instalar 1x, depois automatizar install/teste |
| Caminhos instalados + erros por versão | Doc PR #206 na main | — | — |

## Regras permanentes
- Cada mudança: código + teste + **documentação no git** no mesmo PR.
- Perguntar antes de transferência/deploy pro console.
- Nada travado em gate passa sem corrigir antes de gerar app.
- Não existem defeitos aceitáveis. Sem prova na tela, não declarar funcionando.
- Git em inglês; respostas/docs PT-BR. Nomenclatura DLSZIKA experimental 0.xx.

## Regra final (2026-12-15)
Deniz: desenvolver até os testes finais cumprirem todos os objetivos,
com resultados reais em FG e em rede neural conforme modelo/pesos
cedidos. MLP próprio não substitui o cedido; cópia crua não é frame
gerado; gate não se relaxa. Plano e critério de conclusão em
`docs/FINAL_OBJECTIVES_RULE.md`.
