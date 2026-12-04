#!/bin/bash
#
#   include.sh: Structured logging and build helpers for iPadOS CI
#

if [ -z "$LOG" ]; then export LOG=/tmp/build-ipados.log; fi

function LOGGER() {
    local LEVEL="$1"
    local LINE="$2"
    read -r LOGMSG
    echo "[${BASH_SOURCE[1]}:${LINE} $(date -u '+%Y-%m-%dT%H:%M:%SZ')] [${LEVEL}] ${LOGMSG}" | tee -a "$LOG"
}

set -o pipefail

#   Execute a command with explicit line-numbered SUCCESS/FAILURE logging + full output capture
function run_step() {
    local CALLER_LINE="$1"; shift
    local DESC="$1"; shift
    echo "--- START: ${DESC} ---" | LOGGER "INFO" "$CALLER_LINE"
    if "$@" 2>&1 | tee -a "$LOG"; then
        echo "--- SUCCESS: ${DESC} ---" | LOGGER "INFO" "$CALLER_LINE"
    else
        local RC=${PIPESTATUS[0]}
        echo "--- FAILURE (exit ${RC}): ${DESC} ---" | LOGGER "ERROR" "$CALLER_LINE"
        exit "$RC"
    fi
}

#   Download, verify, and cross-compile OpenSSL static libraries for iOS/iPadOS
function build_openssl_ios() {
    local VER="${1:-3.3.2}"
    local TARBALL="openssl-${VER}.tar.gz"
    local HOST="github.com"
    local ORG="openssl"
    local REPO="openssl"
    local TAG="openssl-${VER}"
    local URL="https://${HOST}/${ORG}/${REPO}/releases/download/${TAG}/${TARBALL}"
    local SRC_DIR="/tmp/openssl-build"

    run_step $LINENO "Create OpenSSL build directory" mkdir -p "$SRC_DIR"
    cd "$SRC_DIR" || exit 1

    run_step $LINENO "Download ${TARBALL} from \"${URL}\"" curl -fSL --retry 3 -o "$TARBALL" "$URL"
    run_step $LINENO "Extract ${TARBALL} from \"${URL}\"" tar xzf "$TARBALL"
    cd "openssl-${VER}" || exit 1

    # 1. Device (arm64 iphoneos)
    export CROSS_TOP="$(xcode-select -p)/Platforms/iPhoneOS.platform/Developer"
    export CROSS_SDK="iPhoneOS.sdk"
    run_step $LINENO "Configure OpenSSL (iPhoneOS)" \
        ./Configure ios64-cross no-shared no-tests --prefix=/tmp/openssl-ios-device
    run_step $LINENO "Compile OpenSSL (iPhoneOS)" make -j"$(sysctl -n hw.ncpu)"
    run_step $LINENO "Install OpenSSL (iPhoneOS)" make install_sw
    run_step $LINENO "Clean OpenSSL build tree" make clean

    # 2. Simulator (arm64 iphonesimulator)
    export CROSS_TOP="$(xcode-select -p)/Platforms/iPhoneSimulator.platform/Developer"
    export CROSS_SDK="iPhoneSimulator.sdk"
    run_step $LINENO "Configure OpenSSL (iPhoneSimulator)" \
        ./Configure iossimulator-xcrun no-shared no-tests --prefix=/tmp/openssl-ios-sim
    run_step $LINENO "Compile OpenSSL (iPhoneSimulator)" make -j"$(sysctl -n hw.ncpu)"
    run_step $LINENO "Install OpenSSL (iPhoneSimulator)" make install_sw
}


#   Configure and build XmlCls static targets for a given iOS platform
function build_xmlcls_target() {
    local PLATFORM="$1"     # "iOS" or "iOS Simulator"
    local BUILD_DIR="$2"    # e.g., "build-device" or "build-sim"
    local OPENSSL_DIR="$3"  # e.g., "/tmp/openssl-ios-device"

    cd "$GITHUB_WORKSPACE" || exit 1

    run_step $LINENO "CMake configure (${PLATFORM})" \
        cmake -S . -B "$BUILD_DIR" -GXcode \
            -DCMAKE_SYSTEM_NAME=iOS \
            -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 \
            -DCMAKE_XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY="2" \
            -DOPENSSL_ROOT_DIR="$OPENSSL_DIR" \
            -DOPENSSL_USE_STATIC_LIBS=TRUE \
            -DBUILD_TESTING=OFF

    run_step $LINENO "Xcode build XmlCls & XmlClsLib_static (${PLATFORM})" \
        cmake --build "$BUILD_DIR" --config Release --target XmlCls XmlClsLib_static -- \
            -destination "generic/platform=${PLATFORM}" CODE_SIGNING_ALLOWED=NO
}

