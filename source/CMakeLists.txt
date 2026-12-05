cmake_minimum_required(VERSION 3.22)
project(NearKey VERSION 0.1.3 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
include(CTest)

if(BUILD_TESTING)
    add_executable(nearkey_proximity_test tests/proximity_test.cpp)
    add_executable(nearkey_unlock_grant_test tests/unlock_grant_test.cpp)
    add_executable(nearkey_phone_request_test tests/phone_request_test.cpp)
    target_include_directories(nearkey_proximity_test PRIVATE ${PROJECT_SOURCE_DIR})
    target_include_directories(nearkey_unlock_grant_test PRIVATE ${PROJECT_SOURCE_DIR})
    target_include_directories(nearkey_phone_request_test PRIVATE ${PROJECT_SOURCE_DIR})
    add_test(NAME proximity_policy COMMAND nearkey_proximity_test)
    add_test(NAME unlock_grant COMMAND nearkey_unlock_grant_test)
    add_test(NAME phone_request COMMAND nearkey_phone_request_test)
endif()

if(NOT WIN32)
    message(STATUS "Building portable policy tests only. Applications require a Windows SDK.")
    return()
endif()

if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "NearKey requires an x64 Windows SDK and MSVC-compatible compiler.")
endif()

enable_language(RC)
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000B)
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/W4> $<$<COMPILE_LANGUAGE:CXX>:/permissive->)

add_library(NearKeyIpc STATIC windows/common/ipc.cpp)
target_link_libraries(NearKeyIpc PUBLIC advapi32)

add_library(NearKeyProtocol STATIC windows/security/protocol.cpp)
target_link_libraries(NearKeyProtocol PUBLIC bcrypt)

add_library(NearKeyProvider SHARED windows/provider/provider.cpp windows/provider/NearKeyProvider.def)
target_link_libraries(NearKeyProvider PRIVATE NearKeyIpc advapi32 gdi32 ole32 secur32 user32 wtsapi32)

add_executable(NearKeyService
    windows/service/service.cpp
    windows/service/config.cpp
    windows/service/pipe_server.cpp
    windows/service/session.cpp
    windows/ble/ble_client.cpp)
target_link_libraries(NearKeyService PRIVATE NearKeyProtocol advapi32 crypt32 runtimeobject
    windowsapp user32 wtsapi32)

add_executable(NearKeySettings WIN32 windows/settings/settings.cpp windows/settings/settings.rc)
target_include_directories(NearKeySettings PRIVATE windows/settings)
target_link_libraries(NearKeySettings PRIVATE NearKeyIpc gdi32 wtsapi32 user32)
target_compile_options(NearKeySettings PRIVATE
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANG_AND_ID:CXX,MSVC>>:/O1>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANG_AND_ID:CXX,Clang>>:/clang:-Oz>")
target_link_options(NearKeySettings PRIVATE /MANIFEST:NO)

if(BUILD_TESTING)
    add_executable(nearkey_protocol_test tests/protocol_test.cpp)
    target_include_directories(nearkey_protocol_test PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(nearkey_protocol_test PRIVATE NearKeyProtocol)
    add_test(NAME cng_protocol COMMAND nearkey_protocol_test)
endif()

install(TARGETS NearKeyProvider NearKeyService NearKeySettings RUNTIME DESTINATION .)
