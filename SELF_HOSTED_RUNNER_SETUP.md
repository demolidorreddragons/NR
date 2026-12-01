# Self-Hosted Runner Setup for PS4 Neural Engine

Este documento descreve como configurar um **GitHub Actions Self-Hosted Runner** Linux com o toolchain OpenOrbis necessário para buildar o PS4 Neural Engine.

---

## 📋 Pré-requisitos da Máquina

| Requisito | Especificação |
|-----------|---------------|
| **OS** | Ubuntu 22.04 LTS (recomendado) ou 24.04 |
| **CPU** | x86_64, 4+ cores |
| **RAM** | 8GB+ (16GB recomendado) |
| **Disco** | 50GB+ livre |
| **Rede** | Acesso à internet + acesso à PS4 (porta 2121 FTP) |
| **Acesso** | sudo/root |

---

## 🚀 Setup Automatizado (Recomendado)

### 1. Gerar Token de Runner

1. Vá em **Settings → Actions → Runners** no repositório GitHub
2. Clique em **"New self-hosted runner"**
3. Selecione **Linux** → **x64**
4. Copie o **token** gerado (ex: `AABBCCDDEEFF...`)

### 2. Executar Script de Setup

Na máquina Linux alvo:

```bash
# Clonar o repositório (ou copiar o script)
git clone https://github.com/SEU_USUARIO/NR.git
cd NR

# Tornar executável
chmod +x tools/setup_self_hosted_runner.sh

# Executar setup (substitua os valores)
sudo ./tools/setup_self_hosted_runner.sh \
  --token "SEU_TOKEN_AQUI" \
  --url "https://github.com/SEU_USUARIO/NR" \
  --name "ps4-neural-engine-runner"
```

O script faz **tudo automaticamente**:
- ✅ Instala dependências do sistema
- ✅ Instala Vulkan SDK (glslangValidator)
- ✅ Instala OpenOrbis SDK v0.5.4
- ✅ Instala GoldHEN Plugins SDK bcea3c7
- ✅ Cria usuário `github-runner`
- ✅ Baixa e configura GitHub Actions Runner v2.319.1
- ✅ Instala como systemd service
- ✅ Faz build de teste completo

### 3. Verificar se Funcionou

```bash
# Status do service
systemctl status actions.runner.*

# Logs em tempo real
journalctl -u actions.runner.* -f

# Verificar se aparece no GitHub
# Settings → Actions → Runners → Deve aparecer "ps4-neural-engine-runner" ✅
```

---

## 🛠️ Setup Manual (Se Preferir Controle Total)

### 1. Dependências do Sistema

```bash
apt-get update
apt-get install -y \
  git cmake ninja-build python3 python3-pip \
  wget curl unzip tar gzip \
  build-essential pkg-config \
  libssl-dev zlib1g-dev \
  software-properties-common
```

### 2. Vulkan SDK (para glslangValidator)

```bash
wget -qO- https://packages.lunarg.com/lunarg-signing-key-pub.asc | tee /etc/apt/trusted.gpg.d/lunarg.asc
add-apt-repository -y "deb https://packages.lunarg.com/vulkan/1.3.296/ $(lsb_release -cs) main"
apt-get update
apt-get install -y vulkan-sdk

# Verificar
glslangValidator --version
```

### 3. OpenOrbis SDK v0.5.4

```bash
# Clonar
git clone --branch v0.5.4 https://github.com/OpenOrbis/OpenOrbis.git /opt/openorbis
chown -R github-runner:github-runner /opt/openorbis

# Verificar
source /opt/openorbis/environment.sh
clang --version
ls -la /opt/openorbis/bin/psbc
ls -la /opt/openorbis/bin/create-fself
```

> ⚠️ **orbis-pub-cmd**: Necessário para criar PKG final. Baixe do **PlayStation Partners** e instale em `/opt/orbis-pub-sdk`. Sem ele, o build gera PRX + shaders mas não PKG.

### 4. GoldHEN Plugins SDK

```bash
git clone https://github.com/GoldHEN/GoldHEN_Plugins_SDK.git /opt/gh_plugins
cd /opt/gh_plugins
git checkout bcea3c7
chown -R github-runner:github-runner /opt/gh_plugins
```

### 5. GitHub Actions Runner

```bash
# Criar usuário
useradd -m -s /bin/bash github-runner
usermod -aG sudo github-runner
echo "github-runner ALL=(ALL) NOPASSWD:ALL" > /etc/sudoers.d/github-runner

# Baixar runner
cd /home/github-runner
RUNNER_VERSION="2.319.1"
wget "https://github.com/actions/runner/releases/download/v${RUNNER_VERSION}/actions-runner-linux-x64-${RUNNER_VERSION}.tar.gz"
tar xzf "actions-runner-linux-x64-${RUNNER_VERSION}.tar.gz"
chown -R github-runner:github-runner /home/github-runner

# Configurar (como github-runner)
sudo -u github-runner bash -c '
  cd /home/github-runner
  ./config.sh \
    --url "https://github.com/SEU_USUARIO/NR" \
    --token "SEU_TOKEN" \
    --name "ps4-neural-engine-runner" \
    --labels "self-hosted,linux,ps4,openorbis,goldhen" \
    --unattended \
    --replace
  
  ./svc.sh install github-runner
  ./svc.sh start
'
```

---

## 🔧 Configuração no GitHub

### Secrets Necessários (Settings → Secrets → Actions)

| Secret | Descrição | Obrigatório |
|--------|-----------|-------------|
| `SSH_HOST` | IP da máquina self-hosted | Para workflow de setup remoto |
| `SSH_USER` | Usuário SSH (ex: ubuntu) | Para workflow de setup remoto |
| `SSH_PRIVATE_KEY` | Chave SSH privada | Para workflow de setup remoto |

> **Nota**: Os secrets acima são só para o workflow `setup_self_hosted_runner.yml` que configura o runner remotamente. Se você rodar o script manualmente na máquina, **não precisa deles**.

### Labels do Runner

O runner deve ter estas labels (configuradas automaticamente pelo script):
- `self-hosted` (obrigatório)
- `linux`
- `ps4`
- `openorbis`
- `goldhen`

O workflow `build_deploy_ps4.yml` usa `runs-on: self-hosted` e o GitHub roteia para runners com essas labels.

---

## ▶️ Executando Builds

### Via GitHub Actions (Recomendado)

1. Vá em **Actions → Build & Deploy PS4 Neural Engine**
2. Clique em **"Run workflow"**
3. Preencha:
   - **PS4 IP**: IP da sua PS4 (ex: `192.168.0.17`)
   - **FTP User**: `ftp` (padrão GoldHEN)
   - **FTP Pass**: (deixe vazio para anonymous)
   - **Deploy**: `true` para instalar na PS4
   - **Build only**: `true` para só buildar (sem PKG/deploy)
4. Clique em **"Run workflow"**

### Build Only (Validação Rápida)

Para testar se o build compila sem fazer deploy:

```yaml
# No workflow_dispatch, defina:
build_only: true
```

Isso pula:
- Criação de PKG (precisa orbis-pub-cmd)
- Deploy FTP
- Upload de PKG

### Pull Request Validation

Push para branch ou PR para `main` roda automaticamente o job `pr-validation`:
- Build PRX + Shaders
- Host unit tests
- **Sem deploy, sem PKG**

---

## 📊 Monitoramento

### Logs do Runner

```bash
# Status
systemctl status actions.runner.*

# Logs live
journalctl -u actions.runner.* -f

# Logs do GitHub Actions
# Vai na aba Actions do repositório
```

### Métricas de Build Esperadas

| Etapa | Tempo Estimado |
|-------|----------------|
| Checkout | ~30s |
| Toolchain verify | ~10s |
| CMake configure | ~1min |
| Build PRX + 11 shaders | ~3-5min |
| Host tests | ~30s |
| PKG build (se tiver orbis-pub-cmd) | ~1min |
| Deploy FTP | ~30s-2min |

**Total**: ~6-10 minutos

---

## 🐛 Troubleshooting

### Runner não aparece no GitHub

```bash
# Verificar service
systemctl status actions.runner.*

# Ver logs de erro
journalctl -u actions.runner.* -n 50

# Reconfigurar
cd /home/github-runner
sudo -u github-runner ./config.sh remove --token SEU_TOKEN
# Rodar setup novamente
```

### Erro: "clang: command not found"

```bash
# Verificar se environment.sh foi sourced
source /opt/openorbis/environment.sh
which clang

# Adicionar ao .bashrc do github-runner
echo "source /opt/openorbis/environment.sh" >> /home/github-runner/.bashrc
```

### Erro: "psbc not found"

```bash
ls -la /opt/openorbis/bin/
# Deve ter: psbc, create-fself, orbis-clang, etc.

# Se não tiver, re-clonar OpenOrbis
rm -rf /opt/openorbis
git clone --branch v0.5.4 https://github.com/OpenOrbis/OpenOrbis.git /opt/openorbis
```

### Erro: "GoldHEN SDK headers not found"

```bash
ls /opt/gh_plugins/include/
# Deve ter: GoldHEN_Hook.h, GoldHEN_Plugins.h, etc.

# Verificar commit
cd /opt/gh_plugins && git log --oneline -1
# Deve ser: bcea3c7
```

### Build falha no CMake

```bash
# Limpar build e tentar novamente
cd platform/ps4/goldhen/plugin
rm -rf build
mkdir build && cd build
source /opt/openorbis/environment.sh
cmake -DCMAKE_TOOLCHAIN_FILE=/opt/openorbis/toolchain.cmake \
      -DGOLDHEN_PLUGIN_SDK=/opt/gh_plugins \
      -DCMAKE_BUILD_TYPE=Release ..
```

### Deploy falha (FTP)

```bash
# Testar conexão manual
ftp 192.168.0.17 2121
# User: ftp, Pass: (enter)

# Verificar se lftp funciona
lftp -u ftp, ftp://192.168.0.17:2121 -e "ls; quit"

# Firewall? Porta 2121 aberta?
sudo ufw allow 2121
```

---

## 🔄 Atualizações

### Atualizar Runner

```bash
cd /home/github-runner
sudo -u github-runner ./svc.sh stop
sudo -u github-runner ./config.sh remove --token SEU_TOKEN
# Rodar setup novamente com nova versão
```

### Atualizar OpenOrbis

```bash
cd /opt/openorbis
git fetch
git checkout v0.5.4  # ou nova versão
source environment.sh
```

### Atualizar GoldHEN SDK

```bash
cd /opt/gh_plugins
git fetch
git checkout bcea3c7  # ou novo commit
```

---

## 📝 Checklist de Validação Pós-Setup

- [ ] Runner aparece em **Settings → Actions → Runners** como "Idle"
- [ ] Labels: `self-hosted, linux, ps4, openorbis, goldhen`
- [ ] `clang --version` funciona como usuário `github-runner`
- [ ] `psbc --version` funciona
- [ ] `create-fself --version` funciona
- [ ] `glslangValidator --version` funciona
- [ ] Build de teste passa (PRX + 11 shaders .sb)
- [ ] Host unit tests passam
- [ ] (Opcional) `orbis-pub-cmd` disponível para PKG
- [ ] (Opcional) Deploy FTP para PS4 funciona

---

## 🆘 Suporte

Se tiver problemas:

1. Verifique logs: `journalctl -u actions.runner.* -n 100`
2. Teste build manual na máquina
3. Abra issue no GitHub com:
   - Logs do runner
   - Output do `./tools/setup_self_hosted_runner.sh`
   - Versão Ubuntu: `lsb_release -a`

---

*Última atualização: 2026-11-30*