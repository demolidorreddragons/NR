# RPI transfer to PS4 /data/pkg (no install)

Registro da mudança de 2026-12-15 (regra: cada mudança exige registro na documentação do git).

## Problema
O workflow `nr-rpi-transfer.yml` baixava o Remote Package Installer do flatz
de `https://dlhb.gamebrew.org/ps4homebrews/remotepackageinstallerps4.7z` e
recebia **403** no runner (curl sem contexto de navegador; Cloudflare na frente
do dlhb). Nada era extraído, transferido ou instalado.

## Mudança
O workflow agora tenta duas fontes legítimas, nesta ordem, e loga qual usou
(`RPI_PKG source=...` / `RPI_TRANSFER_READBACK_VERIFIED source=...`):

1. **flatz original (GameBrew)** — mesmo arquivo de antes, agora com
   `Referer: https://www.gamebrew.org/wiki/Remote_Package_Installer_PS4`,
   user-agent completo de navegador e headers `Accept`/`Accept-Language`.
   Extrai só o `.pkg` do `.7z` com 7-Zip do runner.
2. **Fallback Brewology NextGen** — se o GameBrew falhar, baixa a página
   `https://store.brewology.com/ps4/remote-package-installer-nextgen/`,
   extrai o link direto `https://store.brewology.com/dl/<id>/<arquivo>.pkg`
   do HTML e baixa o `.pkg` (Remote Package Installer NextGen, API legada
   compatível com o protocolo original do flatz na porta 12800).

Antes do upload, o workflow valida o magic de PKG de PS4 (`0x7F 'C' 'N' 'T'`)
para nunca transferir HTML de erro disfarçado de pacote.

## Destino e limites
- Upload FTP (GoldHEN, porta 2121) para **`/data/pkg/remote_pkg_installer.pkg`**
  no PS4 Pro (`192.168.0.17`, ou `vars.PS4_IP`), com readback FTP e comparação
  de bytes/SHA-256.
- **Não instala.** A instalação é manual, uma vez, pelo Deniz na tela; depois
  o RPI aberto na porta 12800 permite automatizar instalações futuras.
- Autorização: Deniz autorizou baixar/extrair/transferir sem instalar em
  2026-12-14 e confirmou a transferência em 2026-12-15.

## Estado
- Transferência confirmada 2026-12-15: run 49533563293, fonte
  `brewology-nextgen` (GameBrew falhou: 7z ausente no runner),
  `/data/pkg/remote_pkg_installer.pkg`, 6619136 bytes,
  SHA-256 `b5056590f8c114335d06477a4833503507a38aaeef1550a0b0672ea5fb13f057`,
  readback verificado, sem instalação.
- Deniz instalou o RPI e confirmou aberto em primeiro plano em
  2026-12-15 ~09:03 -03.
- Sonda somente leitura da porta 12800: workflow `nr-rpi-probe.yml`
  (TCP + POST `/api/is_exists` + GET `/`, sem instalar). Resultado do run
  deve ser registrado aqui quando executado.

## Automação restante (plano, sem instalar nada no console ainda)
1. **Runner como serviço (Windows):** reconfigurar o runner `ps4-lan`
   (`C:\actions-runner`) com `config.cmd --runasservice` (conta do Deniz,
   para manter acesso à LAN/ferramentas) — exige token de registro novo e
   janela admin no PC; depois `Get-Service actions.runner.*` deve mostrar
   Running sem janela aberta. Não executar sem o Deniz presente no PC.
2. **Entrada remota:** Control4Free (payload GoldHEN, porta 4264,
   `scePadVirtualDevice*`, DS4 virtual inclusive na home) é a opção
   pesquisada para abrir jogo e apertar Cima+X sem controle físico;
   alternativa GODsend PS4 (FTP 2121 + RPI 12800 + Control4Free 4264).
   Requer instalar payload/app novo no console — só com autorização.
3. **Screenshot automática:** opções: (a) captura interna do próprio
   plugin NR (framebuffer já mapeado, salvar BMP/PNG via FTP) — sem
   homebrew novo, prova menu/bolinha nos pixels; (b) Remote Play/chiaki
   no PC (exige conta/registro); (c) placa de captura HDMI no PC.
   Recomendado (a) primeiro.
4. **Ciclo completo:** RPI 12800 instala -> klog 3232 confirma plugin ->
   entrada remota abre jogo/Cima+X -> screenshot interna + log -> relatório.
   Prova na tela do Deniz continua sendo a confirmação final.
