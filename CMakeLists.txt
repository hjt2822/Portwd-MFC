cmake_minimum_required(VERSION 3.20)
project(portfwd VERSION 2.0.0 LANGUAGES C RC)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

if(MSVC)
    # The bundled import libraries were produced by MinGW and cannot be linked
    # by MSVC, so the sources are rebuilt with the MSVC toolchain.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # The bundled projects declare older policy versions; keep CMP0091 NEW so
    # the runtime library selection above also applies inside them.
    set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
    # Only the MFC shell needs a C++ compiler; the C build stays available for
    # toolchains that ship none.
    enable_language(CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/third_party_msvc.cmake")
else()
    set(PF_DEPS "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
    set(PF_LIB_DIRS
        "${PF_DEPS}/libssh/lib"
        "${PF_DEPS}/mbedtls/lib"
        "${PF_DEPS}/zlib/lib")

    find_path(PF_LIBSSH_INCLUDE libssh/libssh.h
        PATHS "${PF_DEPS}/libssh/include" NO_DEFAULT_PATH REQUIRED)
    find_path(PF_MBEDTLS_INCLUDE mbedtls/ssl.h
        PATHS "${PF_DEPS}/mbedtls/include" NO_DEFAULT_PATH REQUIRED)
    find_path(PF_ZLIB_INCLUDE zlib.h
        PATHS "${PF_DEPS}/zlib/include" NO_DEFAULT_PATH REQUIRED)

    find_library(PF_LIBSSH NAMES ssh libssh PATHS ${PF_LIB_DIRS} NO_DEFAULT_PATH REQUIRED)
    find_library(PF_LIBMBEDTLS NAMES mbedtls libmbedtls PATHS ${PF_LIB_DIRS} NO_DEFAULT_PATH REQUIRED)
    find_library(PF_LIBMBEDX509 NAMES mbedx509 libmbedx509 PATHS ${PF_LIB_DIRS} NO_DEFAULT_PATH REQUIRED)
    find_library(PF_LIBMBEDCRYPTO NAMES mbedcrypto libmbedcrypto PATHS ${PF_LIB_DIRS} NO_DEFAULT_PATH REQUIRED)
    find_library(PF_LIBZ NAMES zlibstatic z libz PATHS ${PF_LIB_DIRS} NO_DEFAULT_PATH REQUIRED)

    add_library(pf_deps INTERFACE)
    target_compile_definitions(pf_deps INTERFACE LIBSSH_STATIC)
    target_include_directories(pf_deps INTERFACE
        "${PF_LIBSSH_INCLUDE}"
        "${PF_MBEDTLS_INCLUDE}"
        "${PF_ZLIB_INCLUDE}")
    target_link_libraries(pf_deps INTERFACE
        "${PF_LIBSSH}" "${PF_LIBMBEDTLS}" "${PF_LIBMBEDX509}" "${PF_LIBMBEDCRYPTO}" "${PF_LIBZ}"
        ws2_32 winmm crypt32 bcrypt advapi32 user32 gdi32 shell32 ole32 comctl32 uuid iphlpapi)
    # The MinGW toolchain is a posix-threads build; without -static the binary
    # depends on libwinpthread-1.dll.
    target_link_options(pf_deps INTERFACE -static)
endif()

# libvterm 0.3.3, vendored under its MIT license. Build only the library
# sources; the upstream command-line tools and tests are not needed here.
set(PF_VTERM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libvterm")
add_library(pf_vterm STATIC
    "${PF_VTERM_DIR}/src/encoding.c"
    "${PF_VTERM_DIR}/src/keyboard.c"
    "${PF_VTERM_DIR}/src/mouse.c"
    "${PF_VTERM_DIR}/src/parser.c"
    "${PF_VTERM_DIR}/src/pen.c"
    "${PF_VTERM_DIR}/src/screen.c"
    "${PF_VTERM_DIR}/src/state.c"
    "${PF_VTERM_DIR}/src/unicode.c"
    "${PF_VTERM_DIR}/src/vterm.c")
target_include_directories(pf_vterm PUBLIC "${PF_VTERM_DIR}/include"
    PRIVATE "${PF_VTERM_DIR}/src")
target_compile_options(pf_vterm PRIVATE
    "$<$<C_COMPILER_ID:MSVC>:/W3>"
    "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>")

# Toolchain specific flags. The COMPILE_LANGUAGE guard keeps the C options
# away from rc.exe, which rejects /W3 and /utf-8.
if(MSVC)
    set(PF_WARN_FLAGS
        "$<$<COMPILE_LANGUAGE:C>:/W3>"
        "$<$<COMPILE_LANGUAGE:C>:/utf-8>")
    set(PF_RC_INCLUDE_FLAG "/I")
    set(PF_GUI_LINK_OPTIONS "/ENTRY:wWinMainCRTStartup")
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS)
    # Every source file is UTF-8. Targets that do not list PF_WARN_FLAGS still
    # contain Chinese string literals, which cl otherwise decodes with the
    # active code page and rejects with C2001. The language guard keeps the
    # flag away from rc.exe.
    add_compile_options("$<$<COMPILE_LANGUAGE:C>:/utf-8>")
else()
    set(PF_WARN_FLAGS -Wall -Wextra -Wpedantic)
    set(PF_RC_INCLUDE_FLAG "-I")
    set(PF_GUI_LINK_OPTIONS -municode)
endif()

add_library(pf_core STATIC
    src/legacy_rc4.c
    src/pf_dpapi.c
    src/util.c
    src/config.c
    src/log.c
    src/terminal.c
    src/terminal_highlight.c
    src/relay.c
    src/iocp.c
    src/forward.c
    src/socks_server.c
    src/ssh_client.c
    src/sftp_client.c)

target_include_directories(pf_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_options(pf_core PRIVATE ${PF_WARN_FLAGS})
target_link_libraries(pf_core PUBLIC pf_deps pf_vterm)

# ---- application --------------------------------------------------------
add_executable(portfwd WIN32
    src/main.c
    src/app.c
    src/ui/ui_theme.c
    src/ui/ui_controls.c
    src/ui/ui_sync.c
    src/ui/ui_tray.c
    src/ui/ui_main.c
    src/ui/ui_sftp.c
    res/portfwd.rc)
target_compile_definitions(portfwd PRIVATE UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
target_compile_options(portfwd PRIVATE ${PF_WARN_FLAGS})
target_include_directories(portfwd PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/ui")
target_link_libraries(portfwd PRIVATE pf_core dwmapi uxtheme comdlg32 shell32 advapi32)
target_link_options(portfwd PRIVATE ${PF_GUI_LINK_OPTIONS})
set_source_files_properties(res/portfwd.rc PROPERTIES
    COMPILE_FLAGS "${PF_RC_INCLUDE_FLAG}${CMAKE_CURRENT_SOURCE_DIR}/res"
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/res/portfwd.ico")

if(MSVC)
    # MSVC's windows.h still pulls in the winsock 1 header, and the sources and
    # libssh headers that include <winsock2.h> afterwards then fail with C2375
    # (redefinition of the socket API). pf_core's public headers include both,
    # so the define is PUBLIC and every consumer inherits it.
    target_compile_definitions(pf_core PUBLIC WIN32_LEAN_AND_MEAN)
    # res/portfwd.rc embeds the application manifest (DPI awareness, common
    # controls v6). The linker would embed a second one, which CVTRES rejects
    # with CVT1100 (duplicate MANIFEST resource), so leave manifest generation
    # to the resource script.
    target_link_options(portfwd PRIVATE "/MANIFEST:NO")
endif()

# ---- MFC shell ----------------------------------------------------------
# Stage 1 of the migration: an MFC frame hosts the existing window unchanged,
# so the drawing and input code is shared with the Win32 build above. Static
# MFC (flag 1) matches the /MT runtime; linking uafxcw explicitly keeps the
# static flavour working with generators that ignore CMAKE_MFC_FLAG.
if(MSVC)
    set(CMAKE_MFC_FLAG 1)
    add_executable(portfwd_mfc WIN32
        src/ui/mfc_shell.cpp
        src/app.c
        src/ui/ui_theme.c
        src/ui/ui_controls.c
        src/ui/ui_sync.c
        src/ui/ui_tray.c
        src/ui/ui_main.c
        src/ui/ui_sftp.c
        res/portfwd.rc)
    target_compile_definitions(portfwd_mfc PRIVATE
        UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    target_compile_options(portfwd_mfc PRIVATE
        "$<$<COMPILE_LANGUAGE:C>:/W3>"
        "$<$<COMPILE_LANGUAGE:C>:/utf-8>"
        "$<$<COMPILE_LANGUAGE:CXX>:/W3>"
        "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
    target_include_directories(portfwd_mfc PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ui")
    target_link_libraries(portfwd_mfc PRIVATE
        pf_core dwmapi uxtheme comdlg32 shell32 advapi32
        "$<$<CONFIG:Debug>:uafxcwd>$<$<NOT:$<CONFIG:Debug>>:uafxcw>")
    target_link_options(portfwd_mfc PRIVATE ${PF_GUI_LINK_OPTIONS} "/MANIFEST:NO")
endif()

# ---- optional loopback GUI verification tool ----------------------------
option(PF_BUILD_TOOLS "Build the loopback SSH server for manual GUI checks" OFF)
if(PF_BUILD_TOOLS)
    add_executable(mock_sshd_run tools/mock_run.c tests/mock_sshd.c)
    target_include_directories(mock_sshd_run PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    target_link_libraries(mock_sshd_run PRIVATE pf_core)
endif()

# ---- optional regression tests ------------------------------------------
option(BUILD_TESTING "Build regression tests" OFF)
include(CTest)
if(BUILD_TESTING)
add_executable(test_legacy_rc4 tests/test_legacy_rc4.c)
target_link_libraries(test_legacy_rc4 PRIVATE pf_core)

add_executable(test_terminal_highlight tests/test_terminal_highlight.c)
target_link_libraries(test_terminal_highlight PRIVATE pf_core)
add_test(NAME terminal_highlight COMMAND test_terminal_highlight)

add_executable(test_terminal tests/test_terminal.c)
target_link_libraries(test_terminal PRIVATE pf_core)
add_test(NAME terminal COMMAND test_terminal)

add_executable(test_dpapi tests/test_dpapi.c)
target_link_libraries(test_dpapi PRIVATE pf_core)

add_executable(test_util tests/test_util.c)
target_link_libraries(test_util PRIVATE pf_core)

add_executable(test_config tests/test_config.c)
target_link_libraries(test_config PRIVATE pf_core)

add_executable(test_ui_sync tests/test_ui_sync.c src/ui/ui_sync.c)
target_include_directories(test_ui_sync PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ui")
target_compile_definitions(test_ui_sync PRIVATE UNICODE _UNICODE)
target_compile_options(test_ui_sync PRIVATE "$<$<COMPILE_LANGUAGE:C>:/utf-8>")
add_test(NAME ui_sync COMMAND test_ui_sync)

add_executable(test_log tests/test_log.c)
target_link_libraries(test_log PRIVATE pf_core)

add_executable(test_iocp tests/test_iocp.c)
target_link_libraries(test_iocp PRIVATE pf_core)
add_test(NAME iocp COMMAND test_iocp)
set_tests_properties(iocp PROPERTIES TIMEOUT 60)

add_executable(test_forward tests/test_forward.c tests/mock_sshd.c)
target_link_libraries(test_forward PRIVATE pf_core)
add_test(NAME forward COMMAND test_forward)
set_tests_properties(forward PROPERTIES TIMEOUT 120)

add_executable(test_app_terminal tests/test_app_terminal.c tests/mock_sshd.c src/app.c)
target_compile_definitions(test_app_terminal PRIVATE PF_APP_TEST UNICODE _UNICODE)
target_link_libraries(test_app_terminal PRIVATE pf_core)
add_test(NAME app_terminal COMMAND test_app_terminal)
set_tests_properties(app_terminal PROPERTIES TIMEOUT 120)

add_executable(test_sftp tests/test_sftp.c tests/mock_sshd.c)
target_link_libraries(test_sftp PRIVATE pf_core)
add_test(NAME sftp COMMAND test_sftp)
set_tests_properties(sftp PROPERTIES TIMEOUT 90)

add_executable(test_ssh_client tests/test_ssh_client.c tests/mock_sshd.c)
target_link_libraries(test_ssh_client PRIVATE pf_core)

add_test(NAME legacy_rc4 COMMAND test_legacy_rc4)
add_test(NAME dpapi COMMAND test_dpapi)
add_test(NAME util COMMAND test_util)
add_test(NAME config COMMAND test_config)
add_test(NAME log COMMAND test_log)
add_test(NAME ssh_client COMMAND test_ssh_client)
set_tests_properties(ssh_client PROPERTIES TIMEOUT 120)
endif()