#!/bin/bash
# PS4 Neural Engine - Self-Hosted Runner Setup Script
# Run this ON the self-hosted Linux machine (Ubuntu 22.04+ recommended)
#
# Usage:
#   ./tools/setup_self_hosted_runner.sh --token <RUNNER_TOKEN> --url <REPO_URL> --name <RUNNER_NAME>
#
# Prerequisites:
#   - Ubuntu 22.04+ (or compatible)
#   - sudo access
#   - Internet access for downloads
#   - ~10GB free disk space

set -e

# ============================================================================
# Configuration
# ============================================================================

RUNNER_TOKEN=""
REPO_URL=""
RUNNER_NAME="ps4-neural-engine"
RUNNER_VERSION="2.319.1"
OPENORBIS_VERSION="v0.5.4"
GOLDHEN_SDK_COMMIT="bcea3c7"
INSTALL_DIR="/home/github-runner"
OPENORBIS_DIR="/opt/openorbis"
GH_PLUGINS_DIR="/opt/gh_plugins"

# Colors
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m'

log_info() { echo -e "${BLUE}[INFO]${NC} $1"; }
log_success() { echo -e "${GREEN}[SUCCESS]${NC} $1"; }
log_warning() { echo -e "${YELLOW}[WARNING]${NC} $1"; }
log_error() { echo -e "${RED}[ERROR]${NC} $1"; }

# ============================================================================
# Parse Arguments
# ============================================================================

while [[ $# -gt 0 ]]; do
    case $1 in
        --token) RUNNER_TOKEN="$2"; shift 2 ;;
        --url) REPO_URL="$2"; shift 2 ;;
        --name) RUNNER_NAME="$2"; shift 2 ;;
        --version) RUNNER_VERSION="$2"; shift 2 ;;
        --openorbis-dir) OPENORBIS_DIR="$2"; shift 2 ;;
        --gh-plugins-dir) GH_PLUGINS_DIR="$2"; shift 2 ;;
        --install-dir) INSTALL_DIR="$2"; shift 2 ;;
        -h|--help)
            echo "Usage: $0 --token <TOKEN> --url <REPO_URL> [options]"
            echo ""
            echo "Required:"
            echo "  --token       GitHub runner registration token"
            echo "  --url         Repository URL (https://github.com/user/repo)"
            echo ""
            echo "Optional:"
            echo "  --name        Runner name (default: ps4-neural-engine)"
            echo "  --version     Runner version (default: 2.319.1)"
            echo "  --openorbis-dir  OpenOrbis install dir (default: /opt/openorbis)"
            echo "  --gh-plugins-dir GoldHEN SDK install dir (default: /opt/gh_plugins)"
            echo "  --install-dir    Runner install dir (default: /home/github-runner)"
            exit 0
            ;;
        *) log_error "Unknown option: $1"; exit 1 ;;
    esac
done

if [ -z "$RUNNER_TOKEN" ] || [ -z "$REPO_URL" ]; then
    log_error "Missing required arguments: --token and --url"
    exit 1
fi

# ============================================================================
# Main Setup
# ============================================================================

log_info "=== PS4 Neural Engine Self-Hosted Runner Setup ==="
log_info "Runner: $RUNNER_NAME"
log_info "Repo: $REPO_URL"
log_info "OpenOrbis: $OPENORBIS_DIR"
log_info "GoldHEN SDK: $GH_PLUGINS_DIR"
log_info "Install dir: $INSTALL_DIR"

# ------------------------------------------------------------
# 1. System Dependencies
# ------------------------------------------------------------
log_info "Installing system dependencies..."

apt-get update
apt-get install -y \
    git cmake ninja-build python3 python3-pip \
    wget curl unzip tar gzip \
    build-essential pkg-config \
    libssl-dev zlib1g-dev \
    software-properties-common

# ------------------------------------------------------------
# 2. Vulkan SDK (for glslangValidator)
# ------------------------------------------------------------
log_info "Installing Vulkan SDK..."

wget -qO- https://packages.lunarg.com/lunarg-signing-key-pub.asc | tee /etc/apt/trusted.gpg.d/lunarg.asc
add-apt-repository -y "deb https://packages.lunarg.com/vulkan/1.3.296/ $(lsb_release -cs) main"
apt-get update
apt-get install -y vulkan-sdk

# Verify
glslangValidator --version
log_success "Vulkan SDK installed"

# ------------------------------------------------------------
# 3. OpenOrbis SDK
# ------------------------------------------------------------
log_info "Installing OpenOrbis SDK $OPENORBIS_VERSION..."

if [ ! -d "$OPENORBIS_DIR" ]; then
    git clone --branch "$OPENORBIS_VERSION" https://github.com/OpenOrbis/OpenOrbis.git "$OPENORBIS_DIR"
else
    cd "$OPENORBIS_DIR" && git fetch && git checkout "$OPENORBIS_VERSION"
fi

# Make accessible to runner user
chown -R github-runner:github-runner "$OPENORBIS_DIR" 2>/dev/null || true

# Source environment and verify
source "$OPENORBIS_DIR/environment.sh"
log_info "Clang: $(clang --version | head -1)"
log_info "PSBC: $(ls -la $OPENORBIS_DIR/bin/psbc)"
log_info "create-fself: $(ls -la $OPENORBIS_DIR/bin/create-fself)"

# Check for orbis-pub-cmd (may need manual install from PlayStation Partners)
if command -v orbis-pub-cmd &> /dev/null; then
    log_success "orbis-pub-cmd found: $(which orbis-pub-cmd)"
else
    log_warning "orbis-pub-cmd NOT found - PKG building will require manual step"
    log_warning "Download from PlayStation Partners and install to /opt/orbis-pub-sdk"
fi

# ------------------------------------------------------------
# 4. GoldHEN Plugins SDK
# ------------------------------------------------------------
log_info "Installing GoldHEN Plugins SDK ($GOLDHEN_SDK_COMMIT)..."

if [ ! -d "$GH_PLUGINS_DIR" ]; then
    git clone https://github.com/GoldHEN/GoldHEN_Plugins_SDK.git "$GH_PLUGINS_DIR"
fi

cd "$GH_PLUGINS_DIR"
git fetch
git checkout "$GOLDHEN_SDK_COMMIT"

chown -R github-runner:github-runner "$GH_PLUGINS_DIR" 2>/dev/null || true

log_success "GoldHEN SDK installed: $(ls $GH_PLUGINS_DIR/include/*.h 2>/dev/null | wc -l) headers"

# ------------------------------------------------------------
# 5. Create Runner User
# ------------------------------------------------------------
log_info "Setting up github-runner user..."

if ! id "github-runner" &>/dev/null; then
    useradd -m -s /bin/bash github-runner
    usermod -aG sudo github-runner
    echo "github-runner ALL=(ALL) NOPASSWD:ALL" > /etc/sudoers.d/github-runner
fi

# ------------------------------------------------------------
# 6. Download and Configure GitHub Runner
# ------------------------------------------------------------
log_info "Downloading GitHub Actions Runner v$RUNNER_VERSION..."

cd "$INSTALL_DIR"
if [ ! -f "actions-runner-linux-x64-${RUNNER_VERSION}.tar.gz" ]; then
    wget -q "https://github.com/actions/runner/releases/download/v${RUNNER_VERSION}/actions-runner-linux-x64-${RUNNER_VERSION}.tar.gz"
fi

tar xzf "actions-runner-linux-x64-${RUNNER_VERSION}.tar.gz"
chown -R github-runner:github-runner "$INSTALL_DIR"

# Configure runner as github-runner user
log_info "Configuring runner..."

sudo -u github-runner bash -c "
    cd '$INSTALL_DIR'
    ./config.sh \
        --url '$REPO_URL' \
        --token '$RUNNER_TOKEN' \
        --name '$RUNNER_NAME' \
        --labels 'self-hosted,linux,ps4,openorbis,goldhen' \
        --unattended \
        --replace
"

# ------------------------------------------------------------
# 7. Install as Systemd Service
# ------------------------------------------------------------
log_info "Installing runner as systemd service..."

sudo -u github-runner bash -c "
    cd '$INSTALL_DIR'
    ./svc.sh install github-runner
    ./svc.sh start
"

# ------------------------------------------------------------
# 8. Verify Installation
# ------------------------------------------------------------
log_info "Verifying installation..."

sleep 3
systemctl status "actions.runner.*" --no-pager || true

log_info "Testing toolchain as runner user..."
sudo -u github-runner bash -c "
    source '$OPENORBIS_DIR/environment.sh'
    echo '=== Toolchain Verification ==='
    echo 'Clang: '\$(clang --version | head -1)
    echo 'PSBC: '\$(/opt/openorbis/bin/psbc --version 2>&1 | head -1)
    echo 'create-fself: '\$(/opt/openorbis/bin/create-fself --version 2>&1 | head -1)
    echo 'glslangValidator: '\$(glslangValidator --version 2>&1 | head -1)
    echo 'CMake: '\$(cmake --version | head -1)
    echo 'Git: '\$(git --version)
    echo 'Python: '\$(python3 --version)
    echo 'GoldHEN SDK headers: '\$(ls '$GH_PLUGINS_DIR'/include/*.h 2>/dev/null | wc -l)
"

# ------------------------------------------------------------
# 9. Test Build
# ------------------------------------------------------------
log_info "Running test build..."

sudo -u github-runner bash -c "
    cd '$INSTALL_DIR'
    if [ ! -d 'NR' ]; then
        git clone '$REPO_URL' NR
    else
        cd NR && git pull
    fi
"

sudo -u github-runner bash -c "
    cd '$INSTALL_DIR/NR/platform/ps4/goldhen/plugin'
    source '$OPENORBIS_DIR/environment.sh'

    mkdir -p build
    cd build

    echo 'Configuring CMake...'
    cmake -DCMAKE_TOOLCHAIN_FILE='$OPENORBIS_DIR/toolchain.cmake' \
          -DGOLDHEN_PLUGIN_SDK='$GH_PLUGINS_DIR' \
          -DCMAKE_BUILD_TYPE=Release ..

    echo 'Building PRX + Shaders...'
    cmake --build . --target package -j\$(nproc)

    echo ''
    echo '=== Build Artifacts ==='
    ls -la ps4_neural_engine.prx
    ls -la shaders/*.sb
    echo 'Shader count:' \$(ls shaders/*.sb 2>/dev/null | wc -l)
"

log_success "=== Setup Complete! ==="
echo ""
echo "Runner '$RUNNER_NAME' is now registered and running as a service."
echo ""
echo "Next steps:"
echo "1. Go to GitHub Actions > Workflows > 'Build & Deploy PS4 Neural Engine'"
echo "2. Click 'Run workflow' - it will use this self-hosted runner"
echo "3. Provide PS4 IP for deploy (optional)"
echo ""
echo "To check runner status:"
echo "  systemctl status actions.runner.*"
echo ""
echo "To view runner logs:"
echo "  journalctl -u actions.runner.* -f"
echo ""
echo "To stop/start runner:"
echo "  sudo systemctl stop actions.runner.*"
echo "  sudo systemctl start actions.runner.*"