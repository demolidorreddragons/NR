# Cinco itens — 2026-12-14 (regra: cada mudança documentada)
1. GNM smoke: plano opt-in `PNE_GNM_SMOKE_V1`, fail-closed (fence obrigatório) em `health_smoke.h`; submit real segue gated, sem prova no console ainda.
2. Temperatura: sem sensor qualificado no fw 14.02, label honesto `--`; nunca inventar.
3. Health toast: L3+R3+Triângulo mostra loaded/overlay/fps/temp/adapter e loga `health_check`.
4. Mock GNM host: bindings vs manifest, ping-pong 11/12, barrier entre estágios — `test_health_smoke`.
5. Flip pacing: budget derivado do frame medido (metade, teto 16,384µs), fora da faixa = não calibrado fail-closed; calibração existente em `flip_pacing_calibration` mantida.
Prova: host test; console pendente (merge/transfer só com autorização de Deniz).
