# XmlCls - C++ wrapper and C adapter for libxml2
cmake_minimum_required(VERSION 3.21)

# ThinkieWinPro keeps XmlCls, vcpkg, libxml2, and cpp-base64 under the same repos directory.
# vcpkg reads its toolchain and triplet settings during the first project() call.
if(CMAKE_HOST_WIN32)
    if(NOT CMAKE_TOOLCHAIN_FILE AND "$ENV{CMAKE_TOOLCHAIN_FILE}" STREQUAL "")
        get_filename_component(CMAKE_TOOLCHAIN_FILE
            "${CMAKE_CURRENT_SOURCE_DIR}/../vcpkg/scripts/buildsystems/vcpkg.cmake" ABSOLUTE)
    endif()
    if(NOT VCPKG_TARGET_TRIPLET)
        set(VCPKG_TARGET_TRIPLET "x64-windows-static-md")
    endif()
endif()

# Share one release value with Make, C++ and C, including source archives.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS XmlClsVersion.h)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/XmlClsVersion.h" version_line
     REGEX "^#define XMLCLS_VERSION ")
string(REGEX MATCH "[0-9]+[.][0-9]+[.][0-9]+" xmlcls_version "${version_line}")
if(NOT xmlcls_version)
    message(FATAL_ERROR "Cannot read XMLCLS_VERSION from XmlClsVersion.h")
endif()
project(XmlCls VERSION ${xmlcls_version} LANGUAGES C CXX)
message(STATUS "XmlCls ${PROJECT_VERSION}")

set(LIBXML2_BUILD_DIR "" CACHE PATH "Existing MSVC/Ninja libxml2 build directory")
if(WIN32 AND "${LIBXML2_BUILD_DIR}" STREQUAL "")
    set(LIBXML2_BUILD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../libxml2/build-ninja-x64")
endif()
if(LIBXML2_BUILD_DIR)
    cmake_path(ABSOLUTE_PATH LIBXML2_BUILD_DIR BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
    if(NOT EXISTS "${LIBXML2_BUILD_DIR}/CMakeCache.txt")
        message(FATAL_ERROR "No CMakeCache.txt in LIBXML2_BUILD_DIR: ${LIBXML2_BUILD_DIR}")
    endif()
    load_cache("${LIBXML2_BUILD_DIR}" READ_WITH_PREFIX xml_
        CMAKE_HOME_DIRECTORY CMAKE_BUILD_TYPE BUILD_SHARED_LIBS
        LIBXML2_WITH_ICONV LIBXML2_WITH_ICU LIBXML2_WITH_ZLIB LIBXML2_WITH_THREADS)
    if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE AND xml_CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE "${xml_CMAKE_BUILD_TYPE}" CACHE STRING "Build configuration" FORCE)
    endif()
    set(xml_include "${xml_CMAKE_HOME_DIRECTORY}/include")
    if(NOT EXISTS "${xml_include}/libxml/parser.h" OR
       NOT EXISTS "${LIBXML2_BUILD_DIR}/libxml/xmlversion.h")
        message(FATAL_ERROR "Cannot find libxml2's source or generated headers. Check LIBXML2_BUILD_DIR and its original checkout.")
    endif()

    # Upstream MSVC adds d for Debug DLLs and s/sd for static libraries.
    string(TOUPPER "${xml_CMAKE_BUILD_TYPE}" xml_config)
    set(xml_suffix "")
    if(NOT xml_BUILD_SHARED_LIBS AND xml_config MATCHES "^(DEBUG|RELEASE|RELWITHDEBINFO|MINSIZEREL)$")
        set(xml_suffix "s")
    endif()
    if(xml_config STREQUAL "DEBUG")
        string(APPEND xml_suffix "d")
    endif()
    set(xml_stem "${LIBXML2_BUILD_DIR}/libxml2${xml_suffix}")
    if(NOT EXISTS "${xml_stem}.lib")
        message(FATAL_ERROR "Expected MSVC link library ${xml_stem}.lib. Check the libxml2 build directory and configuration.")
    endif()
    if(xml_BUILD_SHARED_LIBS)
        if(NOT EXISTS "${xml_stem}.dll")
            message(FATAL_ERROR "Expected libxml2 runtime ${xml_stem}.dll beside its import library.")
        endif()
        add_library(LibXml2::LibXml2 SHARED IMPORTED)
        set_target_properties(LibXml2::LibXml2 PROPERTIES
            IMPORTED_IMPLIB "${xml_stem}.lib" IMPORTED_LOCATION "${xml_stem}.dll")
    else()
        add_library(LibXml2::LibXml2 STATIC IMPORTED)
        set_target_properties(LibXml2::LibXml2 PROPERTIES IMPORTED_LOCATION "${xml_stem}.lib")
        target_compile_definitions(LibXml2::LibXml2 INTERFACE LIBXML_STATIC)
        target_link_libraries(LibXml2::LibXml2 INTERFACE bcrypt)
        if(xml_LIBXML2_WITH_ICONV)
            find_package(Iconv REQUIRED)
            target_link_libraries(LibXml2::LibXml2 INTERFACE Iconv::Iconv)
        endif()
        if(xml_LIBXML2_WITH_ICU)
            find_package(ICU REQUIRED COMPONENTS uc)
            target_link_libraries(LibXml2::LibXml2 INTERFACE ICU::uc)
        endif()
        if(xml_LIBXML2_WITH_ZLIB)
            find_package(ZLIB REQUIRED)
            target_link_libraries(LibXml2::LibXml2 INTERFACE ZLIB::ZLIB)
        endif()
        if(xml_LIBXML2_WITH_THREADS)
            find_package(Threads REQUIRED)
            target_link_libraries(LibXml2::LibXml2 INTERFACE Threads::Threads)
        endif()
    endif()
    target_include_directories(LibXml2::LibXml2 INTERFACE "${LIBXML2_BUILD_DIR}" "${xml_include}")
    message(STATUS "Using libxml2 from ${xml_stem}.lib")
else()
    find_package(LibXml2 CONFIG QUIET)
    if(NOT TARGET LibXml2::LibXml2)
        find_package(LibXml2 MODULE REQUIRED)
    endif()
endif()
find_package(OpenSSL REQUIRED COMPONENTS Crypto)

set(CPP_BASE64_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../cpp-base64" CACHE PATH
    "Checkout containing cpp-base64's base64.cpp and base64.h")
if(NOT EXISTS "${CPP_BASE64_DIR}")
    find_package(Git REQUIRED)
    message(STATUS "Cloning cpp-base64 into ${CPP_BASE64_DIR}")
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" clone https://github.com/ReneNyffenegger/cpp-base64.git "${CPP_BASE64_DIR}"
        RESULT_VARIABLE clone_result)
    if(NOT clone_result STREQUAL "0")
        message(FATAL_ERROR "git clone of cpp-base64 failed (result: ${clone_result}). See Git output above.")
    endif()
endif()
if(NOT EXISTS "${CPP_BASE64_DIR}/base64.cpp" OR NOT EXISTS "${CPP_BASE64_DIR}/base64.h")
    message(FATAL_ERROR "Expected base64.cpp and base64.h in ${CPP_BASE64_DIR}. Set CPP_BASE64_DIR to the correct checkout.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lib")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lib")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")

if(MSVC)
    add_compile_options(/utf-8)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_compile_options(-fpermissive -Wno-write-strings)
endif()

option(SANITIZE "Enable address and undefined-behavior sanitizers (GCC/Clang)" OFF)
if(SANITIZE)
    if(MSVC OR NOT CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        message(FATAL_ERROR "SANITIZE requires GCC or Clang with -fsanitize support.")
    endif()
    add_compile_options(-g -O0 -fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

# Reuse the core and base64 object files in both standalone static archives
# and in the shared adapter. Consumers of the archives still link Crypto and libxml2.
add_library(XmlClsObjects OBJECT XmlCls.cpp Error.cpp "${CPP_BASE64_DIR}/base64.cpp")
target_include_directories(XmlClsObjects PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${CPP_BASE64_DIR}")
target_link_libraries(XmlClsObjects PUBLIC LibXml2::LibXml2 OpenSSL::Crypto)
target_compile_features(XmlClsObjects PUBLIC cxx_std_17)

# Library names (non-Windows), matching the Makefile:
#   XmlCls           -> XmlCls.a         static C++ library (no "lib" prefix: link by path or -l:XmlCls.a)
#   XmlClsLib        -> libXmlCls.so     C ABI facade + C++ API; XmlCls.py loads it, consumers use -lXmlCls
#                       (libXmlCls.dylib on macOS)
#   XmlClsLib_static -> libXmlCls.a      static form of the same (iOS has no shared libraries)
# Windows keeps XmlCls.lib / XmlClsLib.dll / XmlClsLib_static.lib, because a shared XmlCls.dll's import
# library would collide with the static XmlCls.lib.
add_library(XmlCls STATIC)
target_link_libraries(XmlCls PUBLIC XmlClsObjects)

add_library(XmlClsLib SHARED XmlClsLib.cpp)
target_link_libraries(XmlClsLib PRIVATE XmlClsObjects)
set_target_properties(XmlClsLib PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)

add_library(XmlClsLib_static STATIC XmlClsLib.cpp)
target_link_libraries(XmlClsLib_static PUBLIC XmlClsObjects)
if(WIN32)
    set_target_properties(XmlClsLib PROPERTIES PREFIX "")
else()
    set_target_properties(XmlCls PROPERTIES PREFIX "")
    set_target_properties(XmlClsLib XmlClsLib_static PROPERTIES OUTPUT_NAME XmlCls)
endif()

# cmake --install <build> [--prefix /usr/local]: same layout as "make install".
include(GNUInstallDirs)
install(TARGETS XmlCls XmlClsLib
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES XmlCls.h Error.h XmlClsVersion.h DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")

include(CTest)
if(BUILD_TESTING)
    add_executable(XmlClsVersionTest test_version.c)
    target_link_libraries(XmlClsVersionTest PRIVATE XmlClsLib)
    add_test(NAME XmlCls.version COMMAND XmlClsVersionTest)

    add_executable(XmlClsTest test.cpp)
    target_link_libraries(XmlClsTest PRIVATE XmlCls)
    set_target_properties(XmlClsTest PROPERTIES OUTPUT_NAME test)
    add_test(NAME XmlCls.tests COMMAND XmlClsTest
             WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

    if(WIN32)
        # test.cpp writes to /tmp/..., which Windows resolves to <current drive>:\tmp.
        # Create it on the drive the test runs from, before the test runs.
        cmake_path(GET CMAKE_CURRENT_BINARY_DIR ROOT_NAME test_drive)
        add_test(NAME XmlCls.tmpdir
                 COMMAND "${CMAKE_COMMAND}" -E make_directory "${test_drive}/tmp"
                 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
        set_tests_properties(XmlCls.tmpdir PROPERTIES FIXTURES_SETUP xmlcls_tmp)
        set_tests_properties(XmlCls.tests  PROPERTIES FIXTURES_REQUIRED xmlcls_tmp)
    endif()
endif()

# Stage the libxml2 DLL alongside XmlClsLib.dll and test.exe.
get_target_property(libxml2_type LibXml2::LibXml2 TYPE)
if(WIN32 AND libxml2_type STREQUAL "SHARED_LIBRARY")
    add_custom_target(XmlClsRuntime
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:XmlClsLib>"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:LibXml2::LibXml2>"
                "$<TARGET_FILE_DIR:XmlClsLib>"
        VERBATIM)
    add_dependencies(XmlClsLib XmlClsRuntime)
    if(TARGET XmlClsTest)
        add_dependencies(XmlClsTest XmlClsRuntime)
    endif()
endif()