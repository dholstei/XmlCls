#!/bin/bash
#
#   include.sh: Structured logging and iPadOS cross-compilation helpers
#

set -o pipefail

# Default log path unless overridden by caller environment
if [ -z "$LOG" ]; then export LOG=/tmp/build-ipados.log; fi

# Set VERBOSE=1 in workflow env to stream full command stdout; defaults to concise mode
VERBOSE="${VERBOSE:-0}"

# One deployment target for OpenSSL and XmlCls, so the final app link does not warn
# "object file was built for newer iOS version than being linked".
IPADOS_MIN="${IPADOS_MIN:-16.0}"

# Only arm64 is built: devices are arm64 and the macos-15 runners (Apple Silicon)
# run arm64 simulators. OpenSSL is built arm64-only, so XmlCls must match.
IPADOS_ARCH="arm64"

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
    local TMP_OUT RC
    TMP_OUT=$(mktemp)

    # Temporarily disable errexit so we always trap the exit code and log FAILURE
    set +e
    LOGGER "INFO" "--- START: ${DESC} | CMD: $* ---"

    if [ "$VERBOSE" = "1" ]; then
        "$@" 2>&1 | tee -a "$LOG"
        RC=${PIPESTATUS[0]}
    else
        "$@" >"$TMP_OUT" 2>&1
        RC=$?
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

#   require_file: Fails loudly if a build product is missing, listing what IS in its
#   directory so the log shows where the build actually put things.
#   Args:
#     $1 - Human-readable description
#     $2 - Path that must exist as a regular file (symlinks are followed)
function require_file() {
    local DESC="$1"
    local FILE="$2"
    local DIR

    if [ -z "$FILE" ]; then
        LOGGER "ERROR" "--- FAILURE: ${DESC} | path is empty ---"
        exit 1
    fi
    if [ -f "$FILE" ]; then
        LOGGER "INFO" "--- OK: ${DESC} | ${FILE} ---"
        return 0
    fi

    LOGGER "ERROR" "--- FAILURE: ${DESC} | missing ${FILE} ---"
    DIR=$(dirname "$FILE")
    {
        printf -- '--- Contents of %s ---\n' "$DIR"
        ls -la "$DIR" 2>&1
        printf -- '--- All .a files under %s ---\n' "${FILE%%/*}"
        find "${FILE%%/*}" -name '*.a' 2>&1
    } | tee -a "$LOG"
    exit 1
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
    local NCPU
    NCPU=$(sysctl -n hw.ncpu)

    run_step "Create OpenSSL build directory" mkdir -p "$SRC_DIR"
    cd "$SRC_DIR" || exit 1

    run_step "Download ${TARBALL} from ${URL}" curl -fSL --retry 3 -o "$TARBALL" "$URL"
    run_step "Extract ${TARBALL}" tar xzf "$TARBALL"
    cd "openssl-${VER}" || exit 1

    # 1. Physical iPadOS devices (arm64). The *-xcrun targets find the SDK through
    #    xcrun, so CROSS_TOP/CROSS_SDK are not needed.
    run_step "Configure OpenSSL (iPhoneOS)" \
        ./Configure ios64-xcrun no-shared no-tests no-apps \
            "-mios-version-min=${IPADOS_MIN}" \
            --prefix=/tmp/openssl-ios-device --libdir=lib
    run_step "Compile OpenSSL (iPhoneOS)" make -j"$NCPU"
    run_step "Install OpenSSL (iPhoneOS)" make install_sw
    run_step "Clean OpenSSL build tree" make distclean

    # 2. iPadOS Simulator on Apple Silicon (arm64). Plain iossimulator-xcrun has no
    #    -arch flag, so it silently follows whatever the host happens to be.
    run_step "Configure OpenSSL (iPhoneSimulator)" \
        ./Configure iossimulator-arm64-xcrun no-shared no-tests no-apps \
            "-mios-simulator-version-min=${IPADOS_MIN}" \
            --prefix=/tmp/openssl-ios-sim --libdir=lib
    run_step "Compile OpenSSL (iPhoneSimulator)" make -j"$NCPU"
    run_step "Install OpenSSL (iPhoneSimulator)" make install_sw

    require_file "OpenSSL device libcrypto" /tmp/openssl-ios-device/lib/libcrypto.a
    require_file "OpenSSL simulator libcrypto" /tmp/openssl-ios-sim/lib/libcrypto.a
}

#   build_xmlcls_target: Configures CMake and compiles static XmlCls targets for iOS/iPadOS
#   Args:
#     $1 - Target platform ("iOS" or "iOS Simulator")
#     $2 - CMake build output directory (e.g., "build-device" or "build-sim")
#     $3 - Prefix path to cross-compiled OpenSSL installation
#     $4 - BUILD_TESTING ON|OFF (default OFF); ON adds the XmlClsTest target (test.cpp)
function build_xmlcls_target() {
    local PLATFORM="$1"
    local BUILD_DIR="$2"
    local OPENSSL_DIR="$3"
    local TESTING="${4:-OFF}"
    local SDK="iphoneos"

    if [ "$PLATFORM" = "iOS Simulator" ]; then
        SDK="iphonesimulator"
    fi

    # Ensure we always configure from the repository root
    cd "$GITHUB_WORKSPACE" || exit 1

    require_file "OpenSSL libcrypto for ${PLATFORM}" "${OPENSSL_DIR}/lib/libcrypto.a"

    # Unix Makefiles, not Xcode: a single-config generator puts archives exactly in
    # CMAKE_ARCHIVE_OUTPUT_DIRECTORY (build-*/lib). The Xcode generator adds its own
    # per-config/per-SDK subfolders, which is what broke packaging before.
    # CMAKE_OSX_SYSROOT=iphoneos|iphonesimulator makes CMake pass -isysroot and the
    # matching -mios[-simulator]-version-min flag. libxml2 comes from the iOS SDK.
    # CMAKE_MACOSX_BUNDLE=OFF: CMake defaults it ON for iOS, which would turn test.cpp
    # into bin/test.app; a plain bin/test is what simctl spawn runs. Libraries unaffected.
    run_step "Remove stale ${BUILD_DIR}" rm -rf "$BUILD_DIR"
    run_step "CMake configure (${PLATFORM})" \
        cmake -S . -B "$BUILD_DIR" -G "Unix Makefiles" \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_SYSTEM_NAME=iOS \
            -DCMAKE_FIND_ROOT_PATH="$OPENSSL_DIR" \
            -DCMAKE_OSX_SYSROOT="$SDK" \
            -DCMAKE_OSX_ARCHITECTURES="$IPADOS_ARCH" \
            -DCMAKE_OSX_DEPLOYMENT_TARGET="$IPADOS_MIN" \
            -DCMAKE_MACOSX_BUNDLE=OFF \
            -DOPENSSL_ROOT_DIR="$OPENSSL_DIR" \
            -DOPENSSL_USE_STATIC_LIBS=TRUE \
            -DOPENSSL_INCLUDE_DIR="${OPENSSL_DIR}/include" \
            -DOPENSSL_CRYPTO_LIBRARY="${OPENSSL_DIR}/lib/libcrypto.a" \
            -DOPENSSL_SSL_LIBRARY="${OPENSSL_DIR}/lib/libssl.a" \
            -DBUILD_TESTING="$TESTING"

    run_step "Build XmlCls & XmlClsLib_static (${PLATFORM})" \
        cmake --build "$BUILD_DIR" --target XmlCls XmlClsLib_static \
            --parallel "$(sysctl -n hw.ncpu)" --verbose
}

#   xmlcls_lib_dir: Prints where the archives land for a given build dir
#   (CMAKE_ARCHIVE_OUTPUT_DIRECTORY in CMakeLists.txt).
#   Args:
#     $1 - CMake build directory
function xmlcls_lib_dir() {
    printf '%s/lib' "$1"
}

#   check_archive: Confirms an archive is arm64, built for the right Apple platform,
#   and actually contains the expected object file.
#   Args:
#     $1 - Human-readable description
#     $2 - Archive path
#     $3 - Object-file name stem expected inside (e.g. XmlCls)
#     $4 - Mach-O LC_BUILD_VERSION platform number: 2 = iOS device, 7 = iOS Simulator
function check_archive() {
    local DESC="$1"
    local ARCHIVE="$2"
    local STEM="$3"
    local PLAT="$4"

    require_file "$DESC" "$ARCHIVE"
    run_step "${DESC}: architecture" \
        bash -c 'lipo -info "$1" | tee /dev/stderr | grep -qw arm64' _ "$ARCHIVE"
    run_step "${DESC}: contains ${STEM}.o" \
        bash -c 'ar -t "$1" | tee /dev/stderr | grep -Eq "^$2(\.cpp)?\.o$"' _ "$ARCHIVE" "$STEM"
    run_step "${DESC}: platform ${PLAT}" \
        bash -c 'otool -l "$1" | grep -A3 LC_BUILD_VERSION | tee /dev/stderr | grep -qw "platform $2"' \
            _ "$ARCHIVE" "$PLAT"
}

#   link_xmlcls_test: Builds test.cpp (CMake target XmlClsTest, output bin/test) against
#   libXmlCls.a, static libcrypto and the SDK's libxml2. Linking a real executable is
#   what proves every symbol resolves; building the archives alone never checks that.
#   Args:
#     $1 - Target platform ("iOS" or "iOS Simulator")
#     $2 - CMake build directory (configured by build_xmlcls_target with BUILD_TESTING ON)
function link_xmlcls_test() {
    local PLATFORM="$1"
    local BUILD_DIR="$2"

    cd "$GITHUB_WORKSPACE" || exit 1
    run_step "Link test.cpp (${PLATFORM})" \
        cmake --build "$BUILD_DIR" --target XmlClsTest --parallel "$(sysctl -n hw.ncpu)" --verbose
    require_file "test executable (${PLATFORM})" "${BUILD_DIR}/bin/test"
}

#   boot_ipad_simulator: Boots the newest available iPad simulator and prints its UDID
#   on stdout (all logging goes to stderr/LOG so the caller can capture the UDID).
function boot_ipad_simulator() {
    local UDID
    UDID=$(xcrun simctl list devices available --json | python3 -c '
import json, sys
devs = json.load(sys.stdin)["devices"]
best = None
for runtime, lst in devs.items():
    if ".SimRuntime.iOS-" not in runtime:
        continue
    ver = tuple(int(x) for x in runtime.rsplit("iOS-", 1)[1].split("-"))
    for d in lst:
        if d.get("isAvailable") and d["name"].startswith("iPad"):
            if best is None or ver > best[0]:
                best = (ver, d["udid"], d["name"], runtime)
if best is None:
    sys.exit("no available iPad simulator")
print(best[1])
print("chosen: %s on %s" % (best[2], best[3]), file=sys.stderr)
')
    if [ -z "$UDID" ]; then
        LOGGER "ERROR" "--- FAILURE: no available iPad simulator found ---" >&2
        xcrun simctl list devices available 2>&1 | tee -a "$LOG" >&2
        exit 1
    fi
    # -b boots it if needed and waits until it is fully up
    run_step "Boot iPad simulator ${UDID}" xcrun simctl bootstatus "$UDID" -b >&2
    printf '%s\n' "$UDID"
}

#   run_xmlcls_test_sim: Runs the simulator build of test.cpp on a booted iPad simulator.
#   simctl spawn passes through stdout/stderr and the program's exit code. The full
#   test output is always written to LOG (VERBOSE=1 for this step only).
function run_xmlcls_test_sim() {
    local UDID
    cd "$GITHUB_WORKSPACE" || exit 1
    UDID=$(boot_ipad_simulator) || exit 1
    VERBOSE=1 run_step "Run test.cpp on iPad simulator" \
        xcrun simctl spawn "$UDID" "${GITHUB_WORKSPACE}/build-sim/bin/test"
    run_step "Shut down simulator" xcrun simctl shutdown "$UDID"
}

#   package_xcframeworks: Bundles device and simulator static archives into XCFrameworks
function package_xcframeworks() {
    cd "$GITHUB_WORKSPACE" || exit 1

    local DEV_DIR SIM_DIR DEV_XMLCLS SIM_XMLCLS DEV_LIB SIM_LIB
    DEV_DIR=$(xmlcls_lib_dir build-device)
    SIM_DIR=$(xmlcls_lib_dir build-sim)

    # Use the real archive (libXmlCls.a), not the XmlCls.a POST_BUILD symlink:
    # xcodebuild -create-xcframework copies the file by name and the lib prefix lets
    # consumers link with -lXmlCls.
    DEV_XMLCLS="${DEV_DIR}/libXmlCls.a"
    SIM_XMLCLS="${SIM_DIR}/libXmlCls.a"
    # XmlClsLib_static sets PREFIX "" and OUTPUT_NAME XmlClsLib in CMakeLists.txt
    DEV_LIB="${DEV_DIR}/XmlClsLib.a"
    SIM_LIB="${SIM_DIR}/XmlClsLib.a"

    check_archive "Device XmlCls archive"       "$DEV_XMLCLS" XmlCls    2
    check_archive "Simulator XmlCls archive"    "$SIM_XMLCLS" XmlCls    7
    check_archive "Device XmlClsLib archive"    "$DEV_LIB"    XmlClsLib 2
    check_archive "Simulator XmlClsLib archive" "$SIM_LIB"    XmlClsLib 7

    run_step "Remove old dist" rm -rf dist
    run_step "Prepare public headers" mkdir -p dist/include
    run_step "Copy public headers" cp XmlCls.h Error.h XmlClsVersion.h dist/include/

    run_step "Create XmlCls.xcframework" \
        xcodebuild -create-xcframework \
            -library "$DEV_XMLCLS" -headers dist/include \
            -library "$SIM_XMLCLS" -headers dist/include \
            -output dist/XmlCls.xcframework

    run_step "Create XmlClsLib.xcframework" \
        xcodebuild -create-xcframework \
            -library "$DEV_LIB" -headers dist/include \
            -library "$SIM_LIB" -headers dist/include \
            -output dist/XmlClsLib.xcframework

    # Static XmlCls needs libcrypto at app link time; ship a matching one.
    run_step "Create OpenSSL libcrypto.xcframework" \
        xcodebuild -create-xcframework \
            -library /tmp/openssl-ios-device/lib/libcrypto.a -headers /tmp/openssl-ios-device/include \
            -library /tmp/openssl-ios-sim/lib/libcrypto.a    -headers /tmp/openssl-ios-sim/include \
            -output dist/libcrypto.xcframework

    require_file "XmlCls.xcframework Info.plist" dist/XmlCls.xcframework/Info.plist
    require_file "XmlClsLib.xcframework Info.plist" dist/XmlClsLib.xcframework/Info.plist
}
