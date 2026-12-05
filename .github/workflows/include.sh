#!/bin/bash
#
#   include.sh: Structured logging and iPadOS cross-compilation helpers
#

set -o pipefail

# Default log path unless overridden by caller environment
if [ -z "$LOG" ]; then export LOG=/tmp/build-ipados.log; fi

# Set VERBOSE=1 in workflow env to stream full command stdout; defaults to concise mode
VERBOSE="${VERBOSE:-0}"

#   LOGGER: Writes timestamped messages with the caller's exact file and line number
#   Args:
#     $1 - Log level (INFO, WARN, ERROR)
#     $2 - Log message text
function LOGGER() {
    local LEVEL="$1"
    local LOGMSG="$2"

    # BASH_SOURCE[2] / BASH_LINENO[1] resolve to the script and line that invoked run_step
    local FILE="${BASH_SOURCE[2]:-${BASH_SOURCE[1]:-main}}"
    local LINE="${BASH_LINENO[1]:-${BASH_LINENO[0]:-0}}"

    printf '[%s:%s %s] [%s] %s\n' \
        "$FILE" "$LINE" "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" "$LEVEL" "$LOGMSG" | tee -a "$LOG"
}

#   run_step: Executes a command with explicit START/SUCCESS/FAILURE markers.
#   Captures output to a temporary buffer and dumps the last 60 lines only on failure.
#   Args:
#     $1      - Human-readable step description
#     $2..$N  - Command and arguments to execute
function run_step() {
    local DESC="$1"; shift
    local TMP_OUT
    TMP_OUT=$(mktemp)

    # Temporarily disable errexit so we always trap the exit code and log FAILURE
    set +e
    LOGGER "INFO" "--- START: ${DESC} | CMD: $* ---"

    if [ "$VERBOSE" = "1" ]; then
        "$@" 2>&1 | tee -a "$LOG"
        local RC=${PIPESTATUS[0]}
    else
        "$@" >"$TMP_OUT" 2>&1
        local RC=$?
    fi

    if [ "$RC" -eq 0 ]; then
        LOGGER "INFO" "--- SUCCESS: ${DESC} ---"
        rm -f "$TMP_OUT"
    else
        LOGGER "ERROR" "--- FAILURE (exit ${RC}): ${DESC} | CMD: $* ---"
        if [ "$VERBOSE" != "1" ]; then
            printf -- '--- OUTPUT (tail 60 lines): %s ---\n' "$DESC" >> "$LOG"
            tail -n 60 "$TMP_OUT" | tee -a "$LOG"
        fi
        rm -f "$TMP_OUT"
        exit "$RC"
    fi
}

#   build_openssl_ios: Downloads and cross-compiles static OpenSSL for iPhoneOS & iPhoneSimulator
#   Args:
#     $1 - OpenSSL version string (default: 3.3.2)
function build_openssl_ios() {
    local VER="${1:-3.3.2}"
    local TARBALL="openssl-${VER}.tar.gz"
    local HOST="github.com"
    local ORG="openssl"
    local REPO="openssl"
    local TAG="openssl-${VER}"
    local URL="https://${HOST}/${ORG}/${REPO}/releases/download/${TAG}/${TARBALL}"
    local SRC_DIR="/tmp/openssl-build"

    run_step "Create OpenSSL build directory" mkdir -p "$SRC_DIR"
    cd "$SRC_DIR" || exit 1

    run_step "Download ${TARBALL} from ${URL}" curl -fSL --retry 3 -o "$TARBALL" "$URL"
    run_step "Extract ${TARBALL}" tar xzf "$TARBALL"
    cd "openssl-${VER}" || exit 1

    # 1. Cross-compile static libraries for physical iPadOS/iOS devices (arm64)
    export CROSS_TOP="$(xcode-select -p)/Platforms/iPhoneOS.platform/Developer"
    export CROSS_SDK="iPhoneOS.sdk"
    run_step "Configure OpenSSL (iPhoneOS)" \
        ./Configure ios64-cross no-shared no-tests --prefix=/tmp/openssl-ios-device
    run_step "Compile OpenSSL (iPhoneOS)" make -j"$(sysctl -n hw.ncpu)"
    run_step "Install OpenSSL (iPhoneOS)" make install_sw
    run_step "Clean OpenSSL build tree" make clean

    # 2. Cross-compile static libraries for iPadOS/iOS Simulator
    export CROSS_TOP="$(xcode-select -p)/Platforms/iPhoneSimulator.platform/Developer"
    export CROSS_SDK="iPhoneSimulator.sdk"
    run_step "Configure OpenSSL (iPhoneSimulator)" \
        ./Configure iossimulator-xcrun no-shared no-tests --prefix=/tmp/openssl-ios-sim
    run_step "Compile OpenSSL (iPhoneSimulator)" make -j"$(sysctl -n hw.ncpu)"
    run_step "Install OpenSSL (iPhoneSimulator)" make install_sw
}

#   build_xmlcls_target: Configures CMake and compiles static XmlCls targets for iOS/iPadOS
#   Args:
#     $1 - Xcode destination platform ("iOS" or "iOS Simulator")
#     $2 - CMake build output directory (e.g., "build-device" or "build-sim")
#     $3 - Prefix path to cross-compiled OpenSSL installation
function build_xmlcls_target() {
    local PLATFORM="$1"
    local BUILD_DIR="$2"
    local OPENSSL_DIR="$3"
    local SDK="iphoneos"

    if [ "$PLATFORM" = "iOS Simulator" ]; then
        SDK="iphonesimulator"
    fi

    # Ensure we always configure from the repository root
    cd "$GITHUB_WORKSPACE" || exit 1

    run_step "CMake configure (${PLATFORM})" \
        cmake -S . -B "$BUILD_DIR" -GXcode \
            -DCMAKE_SYSTEM_NAME=iOS \
            -DCMAKE_OSX_SYSROOT="$SDK" \
            -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 \
            -DCMAKE_XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY="2" \
            -DCMAKE_FIND_ROOT_PATH="$OPENSSL_DIR" \
            -DOPENSSL_ROOT_DIR="$OPENSSL_DIR" \
            -DOPENSSL_INCLUDE_DIR="${OPENSSL_DIR}/include" \
            -DOPENSSL_CRYPTO_LIBRARY="${OPENSSL_DIR}/lib/libcrypto.a" \
            -DOPENSSL_SSL_LIBRARY="${OPENSSL_DIR}/lib/libssl.a" \
            -DBUILD_TESTING=OFF

    run_step "Xcode build XmlCls & XmlClsLib_static (${PLATFORM})" \
        cmake --build "$BUILD_DIR" --config Release --target XmlCls XmlClsLib_static -- \
            -sdk "$SDK" -destination "generic/platform=${PLATFORM}" CODE_SIGNING_ALLOWED=NO
}

#   package_xcframeworks: Bundles device and simulator static archives into XCFrameworks
function package_xcframeworks() {
    cd "$GITHUB_WORKSPACE" || exit 1

    run_step "Prepare public headers" mkdir -p dist/include
    run_step "Copy public headers" cp XmlCls.h Error.h dist/include/

    # Locate canonical static archives (-type f skips post-build symlinks like XmlCls.a -> libXmlCls.a)
    local DEV_XMLCLS SIM_XMLCLS DEV_LIB SIM_LIB
    DEV_XMLCLS=$(find build-device/lib -type f -name "*XmlCls.a" ! -name "*XmlClsLib.a" | head -n 1)
    SIM_XMLCLS=$(find build-sim/lib -type f -name "*XmlCls.a" ! -name "*XmlClsLib.a" | head -n 1)
    DEV_LIB=$(find build-device/lib -type f -name "*XmlClsLib.a" | head -n 1)
    SIM_LIB=$(find build-sim/lib -type f -name "*XmlClsLib.a" | head -n 1)

    run_step "Verify device XmlCls archive" test -f "$DEV_XMLCLS"
    run_step "Verify simulator XmlCls archive" test -f "$SIM_XMLCLS"
    run_step "Verify device XmlClsLib archive" test -f "$DEV_LIB"
    run_step "Verify simulator XmlClsLib archive" test -f "$SIM_LIB"

    run_step "Create XmlCls.xcframework" \
        xcodebuild -create-xcframework \
            -library "$DEV_XMLCLS" \
            -headers dist/include \
            -library "$SIM_XMLCLS" \
            -headers dist/include \
            -output dist/XmlCls.xcframework

    run_step "Create XmlClsLib.xcframework" \
        xcodebuild -create-xcframework \
            -library "$DEV_LIB" \
            -headers dist/include \
            -library "$SIM_LIB" \
            -headers dist/include \
            -output dist/XmlClsLib.xcframework
}
