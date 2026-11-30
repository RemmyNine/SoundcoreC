cmake_minimum_required(VERSION 3.14)

project(soundcore_c
    VERSION 1.0.0
    DESCRIPTION "SoundcoreC - Native Windows Soundcore R60i RFCOMM Controller"
    LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
    cui
    GIT_REPOSITORY https://github.com/yappologistic/CUI.git
    GIT_TAG v1.5.0
)
FetchContent_MakeAvailable(cui)

add_executable(soundcore_c
    src/main.c
    src/soundcore_proto.c
    src/bt_rfcomm.c
)

if(WIN32)
    target_sources(soundcore_c PRIVATE src/soundcore_c.rc)
endif()

target_include_directories(soundcore_c PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(soundcore_c PRIVATE
    cui::cui
    ws2_32
    bthprops
)

if(MSVC)
    target_compile_options(soundcore_c PRIVATE
        /W4
        /wd4100
        /wd4201
        /wd4204
        /utf-8
    )
    target_compile_definitions(soundcore_c PRIVATE
        _CRT_SECURE_NO_WARNINGS
        WIN32_LEAN_AND_MEAN
        NOMINMAX
    )
else()
    target_compile_options(soundcore_c PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
    )
    target_compile_definitions(soundcore_c PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
    )
endif()

cui_app_target(soundcore_c)
