#!/bin/bash
# PS4 Neural Engine - Standalone Deploy Script
# Usage: ./tools/deploy_pkg.sh <PS4_IP> [PKG_PATH] [PRX_PATH] [SHADER_DIR] [MODEL_DIR]
#
# This script:
# 1. Uploads PKG to /data/pkg/ (rotates old to /data/pkg/old/)
# 2. Uploads PRX to /data/GoldHEN/plugins/
# 3. Uploads shaders to /data/PS4NeuralEngine/shaders/
# 4. Uploads model files to /data/PS4NeuralEngine/model/
# 5. Updates /data/GoldHEN/plugins.ini
#
# Requires: lftp (sudo apt install lftp)

set -e

PS4_IP="${1:-}"
PKG_FILE="${2:-}"
PRX_FILE="${3:-}"
SHADER_DIR="${4:-}"
MODEL_DIR="${5:-}"

PROJECT_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${PROJECT_ROOT}/platform/ps4/goldhen/plugin/build"

# Auto-detect latest build if not provided
if [ -z "${PKG_FILE}" ]; then
    PKG_FILE="${BUILD_DIR}/ps4_neural_engine_latest.pkg"
    if [ ! -f "${PKG_FILE}" ]; then
        # Find latest timestamped PKG
        PKG_FILE=$(ls -t "${BUILD_DIR}"/ps4_neural_engine_*.pkg 2>/dev/null | head -1)
    fi
fi

if [ -z "${PRX_FILE}" ]; then
    PRX_FILE="${BUILD_DIR}/ps4_neural_engine.prx"
fi

if [ -z "${SHADER_DIR}" ]; then
    SHADER_DIR="${BUILD_DIR}/shaders"
fi

if [ -z "${MODEL_DIR}" ]; then
    MODEL_DIR="${PROJECT_ROOT}/models"
fi

if [ -z "${PS4_IP}" ]; then
    echo "Usage: $0 <PS4_IP> [PKG_PATH] [PRX_PATH] [SHADER_DIR] [MODEL_DIR]"
    echo ""
    echo "Example:"
    echo "  $0 192.168.0.17"
    echo "  $0 192.168.0.17 /path/to/pkg /path/to/prx /path/to/shaders /path/to/models"
    echo ""
    echo "Auto-detects latest build if paths not provided."
    exit 1
fi

if [ ! -f "${PKG_FILE}" ]; then
    echo "ERROR: PKG not found: ${PKG_FILE}"
    exit 1
fi

if [ ! -f "${PRX_FILE}" ]; then
    echo "ERROR: PRX not found: ${PRX_FILE}"
    exit 1
fi

if [ ! -d "${SHADER_DIR}" ]; then
    echo "ERROR: Shader dir not found: ${SHADER_DIR}"
    exit 1
fi

PKG_NAME=$(basename "${PKG_FILE}")
FTP_USER="ftp"
FTP_PASS=""

echo "=== PS4 Neural Engine Deploy ==="
echo "PS4 IP:       ${PS4_IP}"
echo "PKG:          ${PKG_FILE}"
echo "PRX:          ${PRX_FILE}"
echo "Shaders:      ${SHADER_DIR}"
echo "Models:       ${MODEL_DIR}"
echo "Target PKG:   /data/pkg/${PKG_NAME}"
echo ""

# Check lftp
if ! command -v lftp &> /dev/null; then
    echo "ERROR: lftp not installed. Install with: sudo apt install lftp"
    exit 1
fi

# Build and execute lftp script
LFTP_SCRIPT=$(cat <<'LFTP_EOF'
set ftp:ssl-allow no
set net:timeout 10
set net:max-retries 3
open -u __FTP_USER__,__FTP_PASS__ __PS4_IP__ 2121

# Create directories
mkdir -p /data/pkg
mkdir -p /data/pkg/old
mkdir -p /data/GoldHEN/plugins
mkdir -p /data/PS4NeuralEngine/shaders
mkdir -p /data/PS4NeuralEngine/model
mkdir -p /data/PS4NeuralEngine/captures

# ROTATION: Move existing PKGs to old/ (except current)
cls -1 /data/pkg/ps4_neural_engine_*.pkg 2>/dev/null | while read old_pkg; do
    if [ -n "$old_pkg" ] && [ "$old_pkg" != "__PKG_NAME__" ]; then
        echo "Moving old PKG: $old_pkg -> /data/pkg/old/"
        rename "$old_pkg" "/data/pkg/old/$(basename "$old_pkg")"
    fi
done

# Upload new PKG
put __PKG_FILE__ /data/pkg/__PKG_NAME__

# Upload PRX (plugin)
put __PRX_FILE__ /data/GoldHEN/plugins/ps4_neural_engine.prx

# Upload shaders
mirror --reverse --only-newer __SHADER_DIR__ /data/PS4NeuralEngine/shaders/

# Upload model files (if exist)
if [ -f "__MODEL_DIR__/manifest.json" ]; then
    put __MODEL_DIR__/manifest.json /data/PS4NeuralEngine/model/
fi
if [ -f "__MODEL_DIR__/weights.bin" ]; then
    put __MODEL_DIR__/weights.bin /data/PS4NeuralEngine/model/
fi

# Update plugins.ini
cat > /tmp/plugins.ini <<'INI_EOF'
[default]
ps4_neural_engine.prx
INI_EOF
put /tmp/plugins.ini /data/GoldHEN/plugins.ini

bye
LFTP_EOF
)

# Replace placeholders
LFTP_SCRIPT="${LFTP_SCRIPT/__PKG_FILE__/${PKG_FILE}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__PKG_NAME__/${PKG_NAME}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__PS4_IP__/${PS4_IP}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__FTP_USER__/${FTP_USER}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__FTP_PASS__/${FTP_PASS}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__PRX_FILE__/${PRX_FILE}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__SHADER_DIR__/${SHADER_DIR}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__MODEL_DIR__/${MODEL_DIR}}"

echo "Deploying via FTP to ${PS4_IP}..."
echo "${LFTP_SCRIPT}" | lftp

echo ""
echo "=== Deploy Complete ==="
echo "PKG installed to: /data/pkg/${PKG_NAME}"
echo "Old PKGs moved to: /data/pkg/old/"
echo "PRX installed to: /data/GoldHEN/plugins/ps4_neural_engine.prx"
echo "Shaders uploaded to: /data/PS4NeuralEngine/shaders/"
echo "Models uploaded to: /data/PS4NeuralEngine/model/"
echo "plugins.ini updated"
echo ""
echo "NEXT STEPS ON PS4:"
echo "1. Settings -> Debug -> Game -> Package Installer"
echo "2. Select: ps4_neural_engine_${PKG_NAME}"
echo "3. Install"
echo "4. Settings -> GoldHEN -> Restart GoldHEN"
echo ""
echo "ACTIVATE IN GAME:"
echo "  L3 + L1 + Triangle  -> Toggle Neural Engine"
echo "  L3 + L1 + Circle    -> Toggle Telemetry"
echo "  L3 + L1 + Cross     -> Show Stats"