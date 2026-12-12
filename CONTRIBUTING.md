# Como contribuir 🤝

Obrigado por querer ajudar o NR! Este guia é curto de propósito.

## Antes de começar

- Leia o [`README.md`](README.md) — principalmente o **estado honesto
  por componente**. Muita coisa aqui é "código pronto, prova pendente",
  e a gente faz questão de escrever isso.
- Índice da documentação: [`docs/README.md`](docs/README.md).
- Alvo: PS4 Pro (Neo/GFX8), GoldHEN, firmware 14.02. Testes de host
  rodam em qualquer PC com CMake + C++17, sem console.

## Regras da casa (inegociáveis)

1. **Nada enganoso.** Comentário, doc e log só afirmam o que foi medido
   ou provado. Placeholder se chama placeholder. Fixture sintética se
   chama sintética.
2. **Sem simplificar pra ficar verde.** Nada de simplificar shader,
   relaxar validador/CRC, pular teste ou enfraquecer CI. Verde tem que
   ser genuíno, no mesmo HEAD.
3. **Fail-closed.** Sem prova, o componente não liga — e o log diz
   exatamente qual é o bloqueador. Cópia de frame nunca é apresentada
   como frame gerado; sem sensor de temperatura, mostra `--`.
4. **Host ≠ console.** Teste no host prova o host. Funcionamento no
   PS4 só com klog + confirmação na tela. Escreva no PR qual dos dois
   você provou.
5. **Pesos fora do repo.** Manifesto/pesos do DLSZIKA não entram no
   GitHub público, nem em issue, nem em artefato de CI.
6. **Idiomas:** documentação e conversa em português; commits, PRs e
   código em inglês.

## Fluxo

```bash
# 1. fork + branch a partir da main
git checkout -b fix/minha-correcao

# 2. testes de host
cmake -S . -B build -DPNE_HOST_TEST=ON
cmake --build build
ctest --test-dir build --output-on-failure
python3 -m pytest tools/tests

# 3. commit em inglês, mensagem clara
git commit -m "Fix bubble scanout timing proof"

# 4. abra o PR descrevendo:
#    - o que mudou e por quê
#    - o que foi provado (host? console? tela?)
#    - o que continua faltando
```

- Merge só com **todos os checks verdes no mesmo HEAD** e revisão.
- PR pequeno e focado mergeia rápido; PR gigante espera.
- Se o seu PR toca workflow (`.github/workflows/`), avise no texto —
  essa parte tem permissão restrita e pode precisar entrar pela web.

## Onde ajudar agora

- Prova no aparelho: bolinha simples, self-test do shader, FG.
- DLSZIKA: wiring das ativações, dispatch GCN8/PM4.
- FG: custo de síntese em 4K dentro do orçamento.
- Docs: achou algo desatualizado ou enganoso? PR de doc é muito
  bem-vindo — foi assim que este arquivo nasceu. 🙂

## Cafezinho ☕

Curtiu o projeto? Veja [`docs/SPONSORS.md`](docs/SPONSORS.md).
