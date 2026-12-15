# Limpeza de workflows mortos (2026-12-15)

Base: main bf746842 (DLSZIKA experimental 0.29). Inventário: 68 workflows.

## Removidos neste PR
- nr-apply-patch.yml (privilegiado, patch arbitrário)
- stage-neural-rendering-hybrid.yml, stage-neural-rendering-patch.yml, nr-stage-audited-export.yml (stage automático transfere sem perguntar — contra a regra de Deniz)

## Manter (ativos)
host-tests, build-gcn8-compute-shaders, nr-dev-cycle, nr-klog-read, nr-rpi-probe, nr-rpi-transfer, ps4-prx, ps4-control-plane-preflight, ps4-inspect-installed-pkg, nr-preflight-readonly, collect-ps4-install-diagnostics.

## Restante a remover em lote único
One-off numerados/históricos e discovery já cumpridos listados no inventário (ps4-*-003..010, archive duplicados, inspect/audit duplicados, nr-model-inventory, nr-dlszika-semantics-discovery, nr-reference-dump-route, ps4-remote-probe, ps4-rpi-reinstall-021 etc.). Remoção via conector é 1 aprovação por arquivo; lote restante deve ir em commit único via navegador para não inundar cartões.

Correção CI: o contrato antigo do nr-stage-audited-export virou contrato de limpeza (workflows removidos não podem reaparecer), mesmo arquivo de teste executado pelo host-tests.
