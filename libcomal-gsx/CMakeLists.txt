cmake_minimum_required(VERSION 3.16)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 REQUIRED COMPONENTS Gui)

# GSX engine (BDOS 115) and the BDOS extension for libcomal-cpm. No Qt GUI.
add_library(comal-gsx STATIC src/gsx_engine.cpp)
target_include_directories(comal-gsx PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(comal-gsx PUBLIC comal-cpm)

# A GSX screen drawn into a QImage (IDE Graphics panel, pixel tests).
add_library(comal-gsx-raster STATIC src/gsx_raster_device.cpp)
target_link_libraries(comal-gsx-raster PUBLIC comal-gsx Qt6::Gui)

# Run a GSX program headless and save its screen as a PNG.
add_executable(gsx-render tools/gsx_render.cpp)
target_link_libraries(gsx-render PRIVATE comal-gsx-raster)

add_executable(test_gsx tests/test_gsx.cpp)
target_link_libraries(test_gsx PRIVATE comal-gsx-raster)
target_compile_definitions(test_gsx PRIVATE OPENCOMAL_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME gsx COMMAND test_gsx)
set_tests_properties(gsx PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
