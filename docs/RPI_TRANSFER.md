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
- Sem prova no console até o run terminar com
  `RPI_TRANSFER_READBACK_VERIFIED` e o Deniz instalar/abrir o app.
