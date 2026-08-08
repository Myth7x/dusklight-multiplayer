cmake_minimum_required(VERSION 3.25)
project(dusklight_multiplayer CXX)

if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(DUSK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "Path to Dusklight source root")
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_subdirectory("${DUSK_DIR}/sdk" dusk-sdk EXCLUDE_FROM_ALL)
endif ()

add_mod(dusklight_multiplayer
    FEATURES game
    SOURCES
        src/mod.cpp
        src/remote_collision.cpp
        src/tcp_transport.cpp
        src/world_sync.cpp
    MOD_JSON mod.json
)

if (WIN32)
    target_link_libraries(dusklight_multiplayer PRIVATE Ws2_32)
endif ()

option(DUSK_MULTIPLAYER_BUILD_TESTS "Build multiplayer transport tests" ON)
if (DUSK_MULTIPLAYER_BUILD_TESTS)
    enable_testing()
    if (NOT MSVC)
        add_compile_options(-UNDEBUG)
    endif ()

    add_executable(dusklight_multiplayer_protocol_test tests/protocol_test.cpp)
    target_compile_features(dusklight_multiplayer_protocol_test PRIVATE cxx_std_20)
    target_include_directories(dusklight_multiplayer_protocol_test PRIVATE src)
    add_test(NAME dusklight_multiplayer_protocol COMMAND dusklight_multiplayer_protocol_test)

    add_executable(dusklight_multiplayer_tcp_test
        tests/tcp_transport_test.cpp
        src/tcp_transport.cpp
    )
    target_compile_features(dusklight_multiplayer_tcp_test PRIVATE cxx_std_20)
    target_include_directories(dusklight_multiplayer_tcp_test PRIVATE src)
    if (WIN32)
        target_link_libraries(dusklight_multiplayer_tcp_test PRIVATE Ws2_32)
    else ()
        target_link_libraries(dusklight_multiplayer_tcp_test PRIVATE pthread)
    endif ()
    add_test(NAME dusklight_multiplayer_tcp COMMAND dusklight_multiplayer_tcp_test)

    add_executable(dusklight_multiplayer_two_client_test
        tests/two_client_transport_test.cpp
        src/tcp_transport.cpp
    )
    target_compile_features(dusklight_multiplayer_two_client_test PRIVATE cxx_std_20)
    target_include_directories(dusklight_multiplayer_two_client_test PRIVATE src)
    if (WIN32)
        target_link_libraries(dusklight_multiplayer_two_client_test PRIVATE Ws2_32)
    else ()
        target_link_libraries(dusklight_multiplayer_two_client_test PRIVATE pthread)
    endif ()
    add_test(NAME dusklight_multiplayer_two_client COMMAND dusklight_multiplayer_two_client_test)
endif ()

option(DUSK_MULTIPLAYER_BUILD_GAME_TESTS "Register the opt-in two-game integration test" OFF)
if (DUSK_MULTIPLAYER_BUILD_GAME_TESTS)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME dusklight_multiplayer_two_game
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/two_game_integration.py
    )
    set_tests_properties(dusklight_multiplayer_two_game PROPERTIES
        ENVIRONMENT
            "DUSK_RUN_GAME_INTEGRATION=1;DUSK_BIN=${CMAKE_BINARY_DIR}/dusklight;DUSK_MODS=${CMAKE_BINARY_DIR}/mods"
    )
endif ()

option(DUSK_MULTIPLAYER_BUILD_CLOUDFLARED_TESTS "Register the opt-in Cloudflared game test" OFF)
if (DUSK_MULTIPLAYER_BUILD_CLOUDFLARED_TESTS)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME dusklight_multiplayer_two_game_cloudflared
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/two_game_integration.py
    )
    set_tests_properties(dusklight_multiplayer_two_game_cloudflared PROPERTIES
        ENVIRONMENT
            "DUSK_RUN_GAME_INTEGRATION=1;DUSK_NETWORK_MODE=cloudflared;DUSK_BIN=${CMAKE_BINARY_DIR}/dusklight;DUSK_MODS=${CMAKE_BINARY_DIR}/mods"
    )
endif ()
