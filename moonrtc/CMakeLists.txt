cmake_minimum_required(VERSION 3.16)
project(moonrtc C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(MOONRTC_CRYPTO_BACKEND "mbedtls" CACHE STRING "Crypto/DTLS backend: mbedtls or openssl")
option(MOONRTC_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(MOONRTC_BUILD_TESTS "Build MoonRTC C unit tests" ON)
option(MOONRTC_DTLS_SERVER_ONLY "Build MoonRTC with DTLS server role only (size optimization)" OFF)

if(MOONRTC_CRYPTO_BACKEND STREQUAL "openssl")
    find_package(OpenSSL 3.0 REQUIRED)
elseif(MOONRTC_CRYPTO_BACKEND STREQUAL "mbedtls")
    set(MBEDTLS_HINTS "")
    if(DEFINED ENV{MOONRTC_MBEDTLS_PREFIX} AND NOT "$ENV{MOONRTC_MBEDTLS_PREFIX}" STREQUAL "")
        list(APPEND MBEDTLS_HINTS "$ENV{MOONRTC_MBEDTLS_PREFIX}")
    endif()
    list(APPEND MBEDTLS_HINTS
        "${CMAKE_CURRENT_SOURCE_DIR}/.deps/mbedtls-min"
        /opt/homebrew/opt/mbedtls@3
        /usr/local/opt/mbedtls@3
        /opt/homebrew/opt/mbedtls
        /usr/local/opt/mbedtls
    )
    set(MBEDTLS_PREFIX "")
    foreach(_prefix IN LISTS MBEDTLS_HINTS)
        if(EXISTS "${_prefix}/include/mbedtls/build_info.h")
            file(STRINGS "${_prefix}/include/mbedtls/build_info.h" _mbed_ver REGEX "^#define[ \t]+MBEDTLS_VERSION_MAJOR[ \t]+3([^0-9]|$)")
            if(_mbed_ver)
                set(MBEDTLS_PREFIX "${_prefix}")
                break()
            endif()
        endif()
    endforeach()

    if(MBEDTLS_PREFIX)
        find_path(MBEDTLS_INCLUDE_DIR mbedtls/ssl.h PATHS "${MBEDTLS_PREFIX}/include" NO_DEFAULT_PATH)
        if(MOONRTC_DTLS_SERVER_ONLY)
            find_library(MBEDTLS_SRV_LIB mbedtls_srv PATHS "${MBEDTLS_PREFIX}/lib" NO_DEFAULT_PATH)
            if(MBEDTLS_SRV_LIB)
                set(MBEDTLS_SSL_LIB "${MBEDTLS_SRV_LIB}")
            else()
                find_library(MBEDTLS_LIB mbedtls PATHS "${MBEDTLS_PREFIX}/lib" NO_DEFAULT_PATH)
                set(MBEDTLS_SSL_LIB "${MBEDTLS_LIB}")
            endif()
        else()
            find_library(MBEDTLS_LIB mbedtls PATHS "${MBEDTLS_PREFIX}/lib" NO_DEFAULT_PATH)
            set(MBEDTLS_SSL_LIB "${MBEDTLS_LIB}")
        endif()
        find_library(MBEDX509_LIB mbedx509 PATHS "${MBEDTLS_PREFIX}/lib" NO_DEFAULT_PATH)
        find_library(MBEDCRYPTO_LIB mbedcrypto PATHS "${MBEDTLS_PREFIX}/lib" NO_DEFAULT_PATH)
    else()
        find_path(MBEDTLS_INCLUDE_DIR mbedtls/ssl.h
            HINTS /opt/homebrew/opt/mbedtls@3/include /usr/local/opt/mbedtls@3/include /opt/homebrew/opt/mbedtls/include /usr/local/include)
        find_library(MBEDTLS_LIB mbedtls HINTS /opt/homebrew/opt/mbedtls@3/lib /usr/local/opt/mbedtls@3/lib /opt/homebrew/opt/mbedtls/lib /usr/local/lib)
        set(MBEDTLS_SSL_LIB "${MBEDTLS_LIB}")
        find_library(MBEDX509_LIB mbedx509 HINTS /opt/homebrew/opt/mbedtls@3/lib /usr/local/opt/mbedtls@3/lib /opt/homebrew/opt/mbedtls/lib /usr/local/lib)
        find_library(MBEDCRYPTO_LIB mbedcrypto HINTS /opt/homebrew/opt/mbedtls@3/lib /usr/local/opt/mbedtls@3/lib /opt/homebrew/opt/mbedtls/lib /usr/local/lib)
    endif()
else()
    message(FATAL_ERROR "Unsupported MOONRTC_CRYPTO_BACKEND: ${MOONRTC_CRYPTO_BACKEND}")
endif()

if(MOONRTC_ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

set(MOONRTC_SOURCES
    src/slab.c
    src/sdp.c
    src/sdp_answer.c
    src/ice_stun.c
    src/srtp_wrap.c
    src/rtp_rtcp.c
    src/bwe.c
    src/sctp.c
    src/sctp_data.c
    src/moonrtc.c
    src/moonrtc_crypto.c
    src/moonrtc_send.c
    src/moonrtc_transport.c
    src/moonrtc_media.c
)
if(MOONRTC_CRYPTO_BACKEND STREQUAL "openssl")
    list(APPEND MOONRTC_SOURCES src/dtls_openssl.c)
else()
    list(APPEND MOONRTC_SOURCES src/dtls.c)
    if(WIN32)
        list(APPEND MOONRTC_SOURCES src/cng_alt.c)
    elseif(APPLE)
        list(APPEND MOONRTC_SOURCES src/apple_alt.c)
    endif()
endif()

add_library(moonrtc STATIC ${MOONRTC_SOURCES})

target_include_directories(moonrtc
    PUBLIC include
    PRIVATE src
)
if(MOONRTC_CRYPTO_BACKEND STREQUAL "openssl")
    target_compile_definitions(moonrtc PUBLIC MOONRTC_CRYPTO_OPENSSL=1)
else()
    target_include_directories(moonrtc PRIVATE ${MBEDTLS_INCLUDE_DIR})
endif()
if(NOT MSVC)
    target_compile_options(moonrtc PRIVATE -Wall -Wextra -Werror)
else()
    target_compile_options(moonrtc PRIVATE /W3 /experimental:c11atomics)
    target_compile_definitions(moonrtc PRIVATE _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX)
endif()
if(MOONRTC_DTLS_SERVER_ONLY)
    target_compile_definitions(moonrtc PRIVATE MOONRTC_DTLS_SERVER_ONLY=1)
endif()
if(UNIX AND NOT APPLE AND NOT MOONRTC_ENABLE_SANITIZERS)
    target_compile_options(moonrtc PRIVATE
        $<$<CONFIG:Release>:-Os -ffunction-sections -fdata-sections -fvisibility=hidden -fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables -fomit-frame-pointer -fno-ident -fmerge-all-constants>
        $<$<AND:$<CONFIG:Release>,$<C_COMPILER_ID:GNU>>:-flto=auto>
    )
    target_link_options(moonrtc INTERFACE
        $<$<AND:$<CONFIG:Release>,$<C_COMPILER_ID:GNU>>:-flto=auto>
    )
endif()
if(MOONRTC_CRYPTO_BACKEND STREQUAL "openssl")
    target_link_libraries(moonrtc PUBLIC OpenSSL::SSL OpenSSL::Crypto)
else()
    target_link_libraries(moonrtc PUBLIC ${MBEDTLS_SSL_LIB} ${MBEDX509_LIB} ${MBEDCRYPTO_LIB})
endif()

if(UNIX AND NOT APPLE)
    target_link_libraries(moonrtc PUBLIC pthread m)
elseif(APPLE)
    target_link_libraries(moonrtc PUBLIC pthread "-framework Security" "-framework CoreFoundation")
elseif(WIN32)
    target_link_libraries(moonrtc PUBLIC ws2_32 bcrypt)
endif()

if(MOONRTC_BUILD_TESTS)
    enable_testing()
    foreach(t test_sdp test_stun test_rtp_packetizer test_dtls_srtp test_bwe test_bwe_chaos test_sctp test_session)
        add_executable(${t} tests/${t}.c)
        target_include_directories(${t} PRIVATE src)
        if(MOONRTC_CRYPTO_BACKEND STREQUAL "mbedtls")
            target_include_directories(${t} PRIVATE ${MBEDTLS_INCLUDE_DIR})
        endif()
        if(NOT MSVC)
            target_compile_options(${t} PRIVATE -Wall -Wextra -Werror)
        else()
            target_compile_options(${t} PRIVATE /W3 /experimental:c11atomics)
            target_compile_definitions(${t} PRIVATE _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX)
        endif()
        target_link_libraries(${t} PRIVATE moonrtc)
        add_test(NAME ${t} COMMAND ${t})
    endforeach()
endif()
