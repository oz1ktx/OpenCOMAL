cmake_minimum_required(VERSION 3.16)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# TONE and PLAY. FluidSynth plays the tunes and drives the audio output;
# TONE samples are generated here and mixed in (see README.md).
find_package(PkgConfig REQUIRED)
pkg_check_modules(FLUIDSYNTH REQUIRED IMPORTED_TARGET fluidsynth)
find_package(Threads REQUIRED)

add_library(comal-sound STATIC
    src/player.cpp
    src/abc_parser.cpp
)
target_include_directories(comal-sound PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(comal-sound PUBLIC PkgConfig::FLUIDSYNTH Threads::Threads)

# ── Tests ──────────────────────────────────────────────────────────────────
add_executable(test_sound_player tests/test_player.cpp)
target_link_libraries(test_sound_player PRIVATE comal-sound)
add_test(NAME sound_player COMMAND test_sound_player)

add_executable(test_abc_parser tests/test_abc_parser.cpp)
target_link_libraries(test_abc_parser PRIVATE comal-sound)
add_test(NAME abc_parser COMMAND test_abc_parser)
