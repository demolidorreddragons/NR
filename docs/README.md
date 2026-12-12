# Documentação do NR 📚

Índice pra você não se perder. Comece pelo [`../README.md`](../README.md)
e pelo [`../CONTRIBUTING.md`](../CONTRIBUTING.md).

## Estado e auditoria

- [`NEXT_VERSION_AUDIT.md`](NEXT_VERSION_AUDIT.md) — checklist por
  componente da próxima versão, com o log esperado de cada um.
- [`NEURAL_EVIDENCE_GATES.md`](NEURAL_EVIDENCE_GATES.md) — gates de
  evidência do neural/FG (o que precisa provar pra ligar).
- [`GPU_ENHANCE_BLOCKERS.md`](GPU_ENHANCE_BLOCKERS.md) — bloqueadores
  do shader GPU, decodificados bit a bit.

## DLSZIKA (neural)

- [`DLSZIKA.md`](DLSZIKA.md) — schema real do manifesto cedido, loader
  fail-closed, staging do par manifesto+pesos.
- [`DLSZIKA_REWRITE_INPUTS_QUANT.md`](DLSZIKA_REWRITE_INPUTS_QUANT.md) —
  reescrita Jaguar/GCN, empacotamento das entradas e quantização com
  erro medido.
- [`DLSSNR_310_8_3_LAYOUT_AUDIT.md`](DLSSNR_310_8_3_LAYOUT_AUDIT.md) —
  auditoria de layout do modelo cedido.
- [`REFERENCE_DUMP_ROUTE.md`](REFERENCE_DUMP_ROUTE.md) — discovery
  somente leitura e rota de dump de referência.
- [`ADAPTIVE_SUPER_RESOLUTION.md`](ADAPTIVE_SUPER_RESOLUTION.md) —
  super resolução adaptativa (tiles, cache, orçamento) adaptada ao PS4.

## GPU / shaders GCN8

- [`GCN8_SHADER_STAGES.md`](GCN8_SHADER_STAGES.md) — estágios de shader.
- [`GCN8_CHUNK_USAGE_OFFSET.md`](GCN8_CHUNK_USAGE_OFFSET.md) — o teto de
  255 dwords que obrigou redesenhar os kernels (sem simplificar).
- [`GCN8_NEURAL_INFERENCE_RUNTIME.md`](GCN8_NEURAL_INFERENCE_RUNTIME.md)
  — runtime de inferência neural em GCN8.

## Runtime / GoldHEN

- [`PRX_RUNTIME_BRIDGE.md`](PRX_RUNTIME_BRIDGE.md) — ponte do plugin PRX.
- [`PKG_INSTALLER.md`](PKG_INSTALLER.md) — app instalador PKG.
- [`GOLDHEN_PLUGIN_ARCHIVE.md`](GOLDHEN_PLUGIN_ARCHIVE.md) — ZIP do
  plugin pro atualizador local do GoldHEN.
- [`RENDER_CONFIG_MENU.md`](RENDER_CONFIG_MENU.md) — menu de configuração.
- [`FIRST_VISIBLE_EFFECT.md`](FIRST_VISIBLE_EFFECT.md) — primeiro efeito
  visível e como ele foi provado.
- [`TITLE_PROFILE_GOD_OF_WAR_RAGNAROK.md`](TITLE_PROFILE_GOD_OF_WAR_RAGNAROK.md)
  — perfil do primeiro título de teste.

## Processo / infra

- [`HARDWARE_QUALIFICATION_PLAN.md`](HARDWARE_QUALIFICATION_PLAN.md) —
  plano de qualificação no hardware.
- [`PHASE2_PREFLIGHT.md`](PHASE2_PREFLIGHT.md) — preflight somente leitura.
- [`PS4_WINDOWS_BRIDGE.md`](PS4_WINDOWS_BRIDGE.md) e
  [`PS4_CONTROL_PLANE_AUTOMATION.md`](PS4_CONTROL_PLANE_AUTOMATION.md) —
  ponte/automação com o console na rede local.
- [`UPLOAD.md`](UPLOAD.md) — upload manual revisado de diagnósticos.
- [`SPONSORS.md`](SPONSORS.md) — cafezinho ☕ (GitHub Sponsors).

> Achou doc desatualizada ou afirmando o que não foi provado? Abra um PR
> corrigindo — honestidade aqui é feature, não defeito.
