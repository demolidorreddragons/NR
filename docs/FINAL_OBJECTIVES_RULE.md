# Regra final de Deniz (2026-12-15) — objetivos reais, sem substituto

> Ordem de Deniz em 2026-12-15 12:27 -03: "agora é REGRA: desenvolver
> o app até os testes finais cumprir todos os objetivos pedidos por mim,
> o app precisa apresentar resultados reais em FG, e em rede neural de
> acordo com o modelo e os pesos cedidos".

## O que a regra significa

1. O projeto **não fecha** com menu/bolinha apenas, nem com neural
   próprio (MLP) apresentado como se fosse o modelo cedido. O MLP
   próprio é componente auxiliar; o objetivo neural é o **modelo e os
   pesos cedidos** (106 blocos, 157 tensores, manifesto/pesos já
   verificados no console) executando com resultado visível e medido.
2. **Frame Generator** precisa apresentar frame gerado real na tela
   (`may_present_generated=1` só para frame sintetizado DONE; cópia
   crua nunca conta como gerado nem como FPS).
3. Nenhum gate é relaxado para declarar sucesso: `pending==0` do
   midpoint, coerência do par, custo calibrado, blockers de dispatch
   cedido e prova na tela continuam obrigatórios. Gate travado se
   corrige com evidência, não se contorna.
4. "Funcionando" exige prova no console + tela de Deniz. Host verde,
   log e CI são etapas, não conclusão.
5. Cada mudança: código + teste + documentação neste git, no mesmo PR.
6. Transferência/instalação no console só com autorização de Deniz por
   ação (regra de 2026-12-12, mantida).

## Estado na data da regra (main bf746842, DLSZIKA experimental 0.29)

- Mergeados: 0.28 (#205), docs caminhos/erros (#206), status/regra
  doc (#209), cinco itens (#210), launch+captura (#214), 0.29 quatro
  itens (#216; #215 fechado como substituído).
- Automação provada: RPI porta 12800 responde, pipeline dry-run
  provado, klog. Launch/captura/adapter/GNM smoke/pacing implementados,
  **sem prova no console**.
- Neural cedido: `dispatch=0`, 7 blockers de semântica abertos
  (ver `docs/DLSZIKA.md`): `activation_wiring_undeclared`,
  `activation_shapes_undeclared`, `attrs_empty_106_of_106`,
  `weight_internal_order_unproven`,
  `record_framing_payload_unproven`, `pre_post_process_undeclared`,
  `boundary_vectors_unpinned`.
- FG: nenhum frame gerado apresentado; faltam coerência do par
  enfileirado, custo calibrado no console e apresentação real.

## Caminho concreto (ordem de execução)

### A. Prova da base 0.29 no console (aguarda autorização)
Transferir/instalar 0.29 via RPI, lançar título, capturar tela interna
e klog; exigir `adapter_qualified=1`, menu esquerda + bolinha direita,
`written>0`, sem crash/lentidão. Sem essa base, FG/neural não têm
superfície qualificada para apresentar resultado.

### B. Neural cedido — fechar os 7 blockers com evidência
1. Discovery somente leitura na máquina do dono (runner `ps4-lan`,
   `tools/dlszika_semantics_discovery.py`): strings/estatísticas da
   DLL e do manifesto, emitindo só contagens/hashes/vereditos —
   nenhum peso/DLL sai da máquina.
2. Derivar wiring/shapes/attrs apenas do que a evidência declarar;
   o que não for derivável continua blocker nomeado, sem invenção.
3. Boundary vectors: pinar vetores esperado/candidato gerados na
   máquina do dono; sem eles, nenhum wiring é aceito.
4. Só com blockers zerados por evidência: remover nomes de
   `ceded_dispatch_blocker_names()` na mesma mudança, dispatch real
   no executor, resultado comparado aos vetores e visível na tela.

### C. Frame Generator — apresentação real
1. Fechar prova de coerência do par enfileirado no console
   (`pixels_coherent=1`, blocker exato nomeado se falhar).
2. Calibrar custo de síntese 4K dentro de metade do intervalo medido.
3. Stage-1 DONE → stage-2 síntese → frame gerado apresentado,
   `may_present_generated=1`, FPS contando só submits do jogo.
4. Captura interna + tela de Deniz como prova final.

### D. Testes finais (critério de conclusão)
- Menu in-game + bolinha estáveis, navegação instantânea, Exit restaura.
- Neural cedido visível e medido contra boundary vectors.
- FG apresentando frame gerado real sem derrubar o jogo.
- Logs de todos os componentes sem blocker aberto.
- Documentação atualizada e release só depois disso.

## O que não conta como cumprir a regra
- MLP próprio no lugar do modelo cedido.
- Cópia crua contada como frame gerado.
- Log/CI/host apresentados como prova de tela.
- Gate relaxado, placeholder ou stub para ficar verde.

## Gate executável e contradição registrada
`tools/check_final_objectives_gate.py` falha hoje nomeando os 7
blockers + FG não apresentado + neural cedido não visível; só passa
com blockers zerados e evidência de aparelho em
`docs/FINAL_OBJECTIVES_EVIDENCE.md`. Builds experimentais não são
bloqueados por ele; conclusão/release, sim. Registrado: o gate de
geração atual (`tools/dlszika_dispatch_gate.py`) delega ao own-neural
("ceded optional") — isso não cumpre esta regra como critério final
e fica substituído, para conclusão, pelo gate acima.
