# Builds the bundled third-party sources with MSVC.
#
# The MinGW build links the import libraries that ship in third_party/; those
# are not usable by the MSVC linker, so zlib, mbedTLS and libssh are rebuilt
# from third_party/src. Everything ends up static and linked into portfwd.exe.

set(PF_DEPS_SRC "${PROJECT_SOURCE_DIR}/third_party/src")
set(PF_DEPS_BIN "${CMAKE_BINARY_DIR}/deps")

function(pf_dep_extract dir_name archive_name)
    if(NOT EXISTS "${PF_DEPS_BIN}/${dir_name}/CMakeLists.txt")
        file(ARCHIVE_EXTRACT
             INPUT "${PF_DEPS_SRC}/${archive_name}"
             DESTINATION "${PF_DEPS_BIN}")
    endif()
endfunction()

# mbedtls keeps its test and code-generation helpers in the `framework`
# submodule. The release archive contains that directory empty, while the
# top-level CMakeLists.txt refuses to configure without framework/CMakeLists.txt.
# The snapshot below is the submodule commit recorded by the mbedtls v3.6.7 tag
# (Mbed-TLS/mbedtls-framework @ dde0c4a). It is only needed at configure time.
function(pf_dep_mbedtls_framework)
    if(NOT EXISTS "${PF_DEPS_BIN}/mbedtls-3.6.7/framework/CMakeLists.txt")
        file(ARCHIVE_EXTRACT
             INPUT "${PF_DEPS_SRC}/mbedtls-framework-dde0c4a.tar.gz"
             DESTINATION "${PF_DEPS_BIN}/mbedtls-framework")
        file(REMOVE_RECURSE "${PF_DEPS_BIN}/mbedtls-3.6.7/framework")
        file(RENAME
             "${PF_DEPS_BIN}/mbedtls-framework/mbedtls-framework-dde0c4a0e448a0552f18817dcea633bb851fd288"
             "${PF_DEPS_BIN}/mbedtls-3.6.7/framework")
    endif()
endfunction()

pf_dep_extract(zlib-1.3.1 zlib-1.3.1.tar.gz)
pf_dep_extract(mbedtls-3.6.7 mbedtls-3.6.7.tar.gz)
pf_dep_mbedtls_framework()

# MBEDTLS_THREADING_ALT (see mbedtls_msvc_config.h) requires the application
# to define mbedtls_threading_mutex_t in its own "threading_alt.h". mbedTLS
# includes that header relative to its own threading.h, so it has to live in
# the extracted include directory to be visible to both mbedTLS and libssh.
file(COPY "${PROJECT_SOURCE_DIR}/cmake/mbedtls_alt/threading_alt.h"
     DESTINATION "${PF_DEPS_BIN}/mbedtls-3.6.7/include/mbedtls")
pf_dep_extract(libssh-mirror-libssh-0.11.3 libssh-0.11.3.tar.gz)

# Static libraries only, and no per-config directory in the dependencies.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

# `portfwd` has no install rules of its own; the dependencies are linked
# statically. libssh nevertheless declares install(EXPORT libssh-config ...)
# for the `ssh` target it links against mbedtls targets that live outside that
# export set, which aborts generation. Skipping install rule generation avoids
# the export validation and produces no cmake_install.cmake for this build.
set(CMAKE_SKIP_INSTALL_RULES ON)

# ---- zlib ---------------------------------------------------------------
# zlib 1.3.1 still declares cmake_minimum_required(VERSION 2.4.4...3.15.0).
# CMake 4.x rejects policy versions below 3.5, so raise the floor for it.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
# libssh calls find_package(ZLIB); these values keep it from looking in the
# system. ZLIB::ZLIB is wrapped below so it points at the built target.
set(ZLIB_INCLUDE_DIR "${PF_DEPS_BIN}/zlib-1.3.1" CACHE PATH "" FORCE)
set(ZLIB_LIBRARY zlibstatic CACHE STRING "" FORCE)
add_subdirectory("${PF_DEPS_BIN}/zlib-1.3.1" "${PF_DEPS_BIN}/zlib-b" EXCLUDE_FROM_ALL)
unset(CMAKE_POLICY_VERSION_MINIMUM)

if(NOT TARGET ZLIB::ZLIB)
    add_library(ZLIB::ZLIB INTERFACE IMPORTED)
    set_target_properties(ZLIB::ZLIB PROPERTIES
        INTERFACE_LINK_LIBRARIES zlibstatic)
endif()

# ---- mbedTLS ------------------------------------------------------------
# libssh's mbedTLS backend registers its Win32 lock callbacks through
# mbedtls_threading_set_alt() from ssh_init(); without MBEDTLS_THREADING_ALT
# the crypto backend refuses the winlocks callbacks and ssh_init() fails.
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
set(MBEDTLS_USER_CONFIG_FILE
    "${PROJECT_SOURCE_DIR}/cmake/mbedtls_msvc_config.h"
    CACHE FILEPATH "" FORCE)
add_subdirectory("${PF_DEPS_BIN}/mbedtls-3.6.7" "${PF_DEPS_BIN}/mbedtls-b" EXCLUDE_FROM_ALL)

# libssh's FindMbedTLS expects installed libraries. The cache values above the
# add_subdirectory below satisfy its checks, and these wrappers make the
# imported targets resolve to the libraries that were just built.
set(MBEDTLS_INCLUDE_DIR "${PF_DEPS_BIN}/mbedtls-3.6.7/include" CACHE PATH "" FORCE)
set(MBEDTLS_SSL_LIBRARY mbedtls CACHE STRING "" FORCE)
set(MBEDTLS_X509_LIBRARY mbedx509 CACHE STRING "" FORCE)
set(MBEDTLS_CRYPTO_LIBRARY mbedcrypto CACHE STRING "" FORCE)

if(NOT TARGET MbedTLS::mbedcrypto)
    add_library(MbedTLS::mbedcrypto INTERFACE IMPORTED)
    set_target_properties(MbedTLS::mbedcrypto PROPERTIES
        INTERFACE_LINK_LIBRARIES mbedcrypto)
endif()
if(NOT TARGET MbedTLS::mbedx509)
    add_library(MbedTLS::mbedx509 INTERFACE IMPORTED)
    set_target_properties(MbedTLS::mbedx509 PROPERTIES
        INTERFACE_LINK_LIBRARIES mbedx509)
endif()
if(NOT TARGET MbedTLS::mbedtls)
    add_library(MbedTLS::mbedtls INTERFACE IMPORTED)
    set_target_properties(MbedTLS::mbedtls PROPERTIES
        INTERFACE_LINK_LIBRARIES mbedtls)
endif()

# ---- libssh -------------------------------------------------------------
set(WITH_ZLIB ON CACHE BOOL "" FORCE)
set(WITH_MBEDTLS ON CACHE BOOL "" FORCE)
set(WITH_GCRYPT OFF CACHE BOOL "" FORCE)
set(WITH_GSSAPI OFF CACHE BOOL "" FORCE)
set(WITH_NACL OFF CACHE BOOL "" FORCE)
set(WITH_PCAP OFF CACHE BOOL "" FORCE)
set(WITH_SERVER ON CACHE BOOL "" FORCE)   # tests/mock_sshd.c needs the server API
set(WITH_SFTP ON CACHE BOOL "" FORCE)
set(WITH_EXAMPLES OFF CACHE BOOL "" FORCE)
# libssh always adds its doc/ subdirectory, and its find_package(Doxygen)
# picks up any doxygen on PATH. The API documentation is not part of this
# build, and the MinGW doxygen that may be on PATH cannot write its template
# into a build tree whose path is non-ASCII, which aborts configuration.
set(CMAKE_DISABLE_FIND_PACKAGE_Doxygen ON)
set(WITH_SYMBOL_VERSIONING OFF CACHE BOOL "" FORCE)
set(UNIT_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${PF_DEPS_BIN}/libssh-mirror-libssh-0.11.3" "${PF_DEPS_BIN}/libssh-b" EXCLUDE_FROM_ALL)

# ---- dependency interface ----------------------------------------------
# ssh carries its own usage requirements: include directories (including the
# generated libssh_version.h) and the PUBLIC LIBSSH_STATIC define.
add_library(pf_deps INTERFACE)
target_include_directories(pf_deps INTERFACE
    "${PF_DEPS_BIN}/mbedtls-3.6.7/include"
    "${PF_DEPS_BIN}/zlib-1.3.1"
    # zlib generates zconf.h into its own build directory.
    "${PF_DEPS_BIN}/zlib-b"
    "${PF_DEPS_BIN}/libssh-mirror-libssh-0.11.3/include")
target_link_libraries(pf_deps INTERFACE
    ssh
    ws2_32 winmm crypt32 bcrypt advapi32 user32 gdi32 shell32 ole32 comctl32 uuid iphlpapi)
