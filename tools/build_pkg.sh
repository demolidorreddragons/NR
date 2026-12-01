#!/bin/bash
# PS4 Neural Engine - PKG Builder + Deploy Helper
# Run from project root after building PRX with CMake
#
# Usage:
#   ./tools/build_pkg.sh              # Build PKG only
#   ./tools/build_pkg.sh --deploy     # Build + generate deploy script
#   ./tools/build_pkg.sh --ftp <ip>   # Build + deploy via FTP (requires lftp)

set -e

PROJECT_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${PROJECT_ROOT}/platform/ps4/goldhen/plugin/build"
PKG_ROOT="${BUILD_DIR}/pkg_root"
TITLE_ID="0x3800000000000011"
CONTENT_ID="UP0000-PNE00001_00-PS4NEURALENGINE0"
VERSION="01.00"

# Timestamp for versioning
TIMESTAMP=$(date +"%Y%m%d_%H%M%S")
PKG_NAME="ps4_neural_engine_${TIMESTAMP}.pkg"
PKG_OUTPUT="${BUILD_DIR}/${PKG_NAME}"
LATEST_SYMLINK="${BUILD_DIR}/ps4_neural_engine_latest.pkg"

DEPLOY_MODE=false
FTP_HOST=""
FTP_USER="ftp"
FTP_PASS=""

# Parse args
while [[ $# -gt 0 ]]; do
    case $1 in
        --deploy) DEPLOY_MODE=true; shift ;;
        --ftp) FTP_HOST="$2"; DEPLOY_MODE=true; shift 2 ;;
        --ftp-user) FTP_USER="$2"; shift 2 ;;
        --ftp-pass) FTP_PASS="$2"; shift 2 ;;
        *) echo "Unknown option: $1"; exit 1 ;;
    esac
done

echo "=== PS4 Neural Engine PKG Builder ==="
echo "Project: ${PROJECT_ROOT}"
echo "Build:   ${BUILD_DIR}"
echo "PKG Root: ${PKG_ROOT}"
echo "Output:  ${PKG_NAME}"
if [ "$DEPLOY_MODE" = true ]; then
    echo "Deploy:  Enabled${FTP_HOST:+ (FTP -> $FTP_HOST)}"
fi

# Verify PRX exists
PRX_FILE="${BUILD_DIR}/ps4_neural_engine.prx"
if [ ! -f "${PRX_FILE}" ]; then
    echo "ERROR: PRX not found at ${PRX_FILE}"
    echo "Run cmake --build first"
    exit 1
fi

# Verify shaders
SHADER_DIR="${BUILD_DIR}/shaders"
if [ ! -d "${SHADER_DIR}" ]; then
    echo "ERROR: Shader directory not found at ${SHADER_DIR}"
    exit 1
fi

SB_COUNT=$(ls -1 "${SHADER_DIR}"/*.sb 2>/dev/null | wc -l)
echo "Found ${SB_COUNT} shader binaries"

# Create PKG structure
echo "Creating PKG structure..."
rm -rf "${PKG_ROOT}"
mkdir -p "${PKG_ROOT}/sce_sys"
mkdir -p "${PKG_ROOT}/data/GoldHEN/plugins"
mkdir -p "${PKG_ROOT}/data/PS4NeuralEngine/shaders"
mkdir -p "${PKG_ROOT}/data/PS4NeuralEngine/model"
mkdir -p "${PKG_ROOT}/data/PS4NeuralEngine/captures"

# Copy PRX
cp "${PRX_FILE}" "${PKG_ROOT}/data/GoldHEN/plugins/ps4_neural_engine.prx"

# Copy shaders
cp "${SHADER_DIR}"/*.sb "${PKG_ROOT}/data/PS4NeuralEngine/shaders/"

# Copy model files (if exist)
if [ -f "${PROJECT_ROOT}/models/manifest.json" ]; then
    cp "${PROJECT_ROOT}/models/manifest.json" "${PKG_ROOT}/data/PS4NeuralEngine/model/"
    echo "Copied manifest.json"
fi

if [ -f "${PROJECT_ROOT}/models/weights.bin" ]; then
    cp "${PROJECT_ROOT}/models/weights.bin" "${PKG_ROOT}/data/PS4NeuralEngine/model/"
    echo "Copied weights.bin"
fi

# Create param.sfo
cat > "${PKG_ROOT}/sce_sys/param.sfo" <<EOF
<?xml version="1.0" encoding="utf-8"?>
<paramsfo add_hidden="false">
  <param key="TITLE_ID" fmt="utf8" max_len="16">${TITLE_ID}</param>
  <param key="CONTENT_ID" fmt="utf8" max_len="48">${CONTENT_ID}</param>
  <param key="CATEGORY" fmt="int32" max_len="4">gd</param>
  <param key="VERSION" fmt="utf8" max_len="8">${VERSION}</param>
  <param key="TITLE" fmt="utf8" max_len="128">PS4 Neural Engine</param>
  <param key="TITLE_EN" fmt="utf8" max_len="128">PS4 Neural Engine</param>
  <param key="TITLE_JA" fmt="utf8" max_len="128">PS4 Neural Engine</param>
  <param key="APP_VER" fmt="utf8" max_len="8">${VERSION}</param>
  <param key="SDK_VERSION" fmt="utf8" max_len="16">14.02</param>
</paramsfo>
EOF

# Build PKG using orbis-pub-cmd if available
if command -v orbis-pub-cmd &> /dev/null; then
    echo ""
    echo "Building PKG with orbis-pub-cmd..."
    orbis-pub-cmd pkg_create "${PKG_ROOT}" "${PKG_OUTPUT}"

    # Create/update latest symlink
    ln -sf "${PKG_NAME}" "${LATEST_SYMLINK}"

    echo "PKG created: ${PKG_OUTPUT}"
    echo "Latest:    ${LATEST_SYMLINK}"
else
    echo ""
    echo "orbis-pub-cmd not found - PKG root prepared for manual build"
    echo "PKG root ready at: ${PKG_ROOT}"
    echo ""
    echo "To build final PKG manually:"
    echo "  orbis-pub-cmd pkg_create ${PKG_ROOT} ${PKG_OUTPUT}"
    exit 0
fi

# ============================================================================
# DEPLOY HELPER GENERATION
# ============================================================================

if [ "$DEPLOY_MODE" = true ]; then
    DEPLOY_SCRIPT="${BUILD_DIR}/deploy_${TIMESTAMP}.sh"

    cat > "${DEPLOY_SCRIPT}" <<'DEPLOY_EOF'
#!/bin/bash
# PS4 Neural Engine - Auto Deploy with Rotation
# Run on build machine: ./deploy_<timestamp>.sh
# Requires: lftp (for FTP deploy)

set -e

PKG_FILE="__PKG_FILE__"
PS4_IP="__PS4_IP__"
FTP_USER="__FTP_USER__"
FTP_PASS="__FTP_PASS__"
TIMESTAMP="__TIMESTAMP__"

PKG_DIR="/data/pkg"
OLD_DIR="/data/pkg/old"
PLUGIN_DIR="/data/GoldHEN/plugins"

echo "=== PS4 Neural Engine Deploy ==="
echo "PKG:     ${PKG_FILE}"
echo "PS4 IP:  ${PS4_IP}"
echo "Target:  ${PKG_DIR}/"

# Check lftp
if ! command -v lftp &> /dev/null; then
    echo "ERROR: lftp not installed. Install with: sudo apt install lftp"
    exit 1
fi

# Build lftp script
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

# ROTATION: Move existing PKG to old/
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

# Restart GoldHEN (requires GoldHEN REST API or manual)
# quote SITE RESTART_GOLDHEN

bye
LFTP_EOF
)

# Replace placeholders
LFTP_SCRIPT="${LFTP_SCRIPT/__PKG_FILE__/${PKG_FILE}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__PKG_NAME__/$(basename ${PKG_FILE})}"
LFTP_SCRIPT="${LFTP_SCRIPT/__PS4_IP__/${PS4_IP}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__FTP_USER__/${FTP_USER}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__FTP_PASS__/${FTP_PASS}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__PRX_FILE__/${PRX_FILE}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__SHADER_DIR__/${SHADER_DIR}}"
LFTP_SCRIPT="${LFTP_SCRIPT/__MODEL_DIR__/${PROJECT_ROOT}/models}"

# Execute
echo "Deploying via FTP..."
echo "${LFTP_SCRIPT}" | lftp

echo ""
echo "=== Deploy Complete ==="
echo "PKG installed to: /data/pkg/$(basename ${PKG_FILE})"
echo "Old PKGs moved to: /data/pkg/old/"
echo ""
echo "On PS4: Settings -> Debug -> Game -> Package Installer -> Install ps4_neural_engine_${TIMESTAMP}.pkg"
echo "Then: Settings -> GoldHEN -> Restart GoldHEN"

DEPLOY_EOF

    # Replace placeholders in deploy script
    sed -i "s|__PKG_FILE__|${PKG_OUTPUT}|g" "${DEPLOY_SCRIPT}"
    sed -i "s|__PKG_NAME__|${PKG_NAME}|g" "${DEPLOY_SCRIPT}"
    sed -i "s|__PS4_IP__|${FTP_HOST}|g" "${DEPLOY_SCRIPT}"
    sed -i "s|__FTP_USER__|${FTP_USER}|g" "${DEPLOY_SCRIPT}"
    sed -i "s|__FTP_PASS__|${FTP_PASS}|g" "${DEPLOY_SCRIPT}"
    sed -i "s|__TIMESTAMP__|${TIMESTAMP}|g" "${DEPLOY_SCRIPT}"
    sed -i "s|__PRX_FILE__|${PRX_FILE}|g" "${DEPLOY_SCRIPT}"
    sed -i "s|__SHADER_DIR__|${SHADER_DIR}|g" "${DEPLOY_SCRIPT}"
    sed -i "s|__MODEL_DIR__|${PROJECT_ROOT}/models|g" "${DEPLOY_SCRIPT}"
    sed -i "s|__PROJECT_ROOT__|${PROJECT_ROOT}|g" "${DEPLOY_SCRIPT}"

    chmod +x "${DEPLOY_SCRIPT}"

    echo ""
    echo "=== Deploy Script Generated ==="
    echo "Run: ${DEPLOY_SCRIPT}"
    echo ""
    echo "This will:"
    echo "  1. Upload PKG to /data/pkg/${PKG_NAME}"
    echo "  2. Move any old PKGs to /data/pkg/old/"
    echo "  3. Upload PRX to /data/GoldHEN/plugins/"
    echo "  4. Upload shaders to /data/PS4NeuralEngine/shaders/"
    echo "  5. Upload model files to /data/PS4NeuralEngine/model/"
    echo "  6. Update /data/GoldHEN/plugins.ini"
    echo ""
    echo "Then on PS4: Settings -> Debug -> Game -> Package Installer -> Install"
    echo "Then: Settings -> GoldHEN -> Restart GoldHEN"
fi

echo ""
echo "=== Done ==="