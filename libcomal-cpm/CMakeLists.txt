cmake_minimum_required(VERSION 3.16)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 REQUIRED COMPONENTS Core)

# Digital Research's CCP (command prompt), embedded as a byte array.
set(CCP_BINARY ${CMAKE_CURRENT_SOURCE_DIR}/ccp/CCP.BIN)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CCP_BINARY})
file(READ ${CCP_BINARY} CCP_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," CCP_BYTES "${CCP_HEX}")
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ccp_image.inc CONTENT "@CCP_BYTES@\n" @ONLY)
# The same assembled one page lower, to relocate the CCP below RSXs.
set(CCP_LOW_BINARY ${CMAKE_CURRENT_SOURCE_DIR}/ccp/CCP-E700.BIN)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CCP_LOW_BINARY})
file(READ ${CCP_LOW_BINARY} CCP_LOW_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," CCP_LOW_BYTES "${CCP_LOW_HEX}")
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ccp_image_low.inc CONTENT "@CCP_LOW_BYTES@\n" @ONLY)

add_library(comal-cpm STATIC
    src/comal_cpm_backend.cpp
    src/z80_com_loader.cpp
)

add_dependencies(comal-cpm sjasmplus)

target_include_directories(comal-cpm
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}
)

target_compile_definitions(comal-cpm PRIVATE
    OPENCOMAL_SJASMPLUS_PATH="$<TARGET_FILE:sjasmplus>"
)

target_link_libraries(comal-cpm
    PUBLIC Qt6::Core
    PUBLIC Z80
)

# Command-line runner for CP/M .COM programs (and Z80 sources).
add_executable(cpm-run tools/cpm_run.cpp)
target_link_libraries(cpm-run PRIVATE comal-cpm)

# Regression runs of original CP/M binaries in tests/cpm (see its README).
set(CPM_FIXTURES ${CMAKE_SOURCE_DIR}/tests/cpm)
function(add_cpm_program_test name pass_regex)
    add_test(NAME ${name} COMMAND cpm-run ${ARGN})
    set_tests_properties(${name} PROPERTIES
        PASS_REGULAR_EXPRESSION "${pass_regex}"
        FAIL_REGULAR_EXPRESSION "Unsupported BDOS|Internal error|instruction limit"
        TIMEOUT 30)
endfunction()

add_cpm_program_test(cpm_dump_file "0000 48 45 4C 4C 4F 20 43 50 2F 4D 0D 0A 53 45 43 4F"
    -m 5000000 -d ${CPM_FIXTURES} ${CPM_FIXTURES}/cpm22/DUMP.COM test.txt)
add_cpm_program_test(cpm_dump_no_argument "NO INPUT FILE PRESENT ON DISK"
    -m 5000000 -d ${CPM_FIXTURES} ${CPM_FIXTURES}/cpm22/DUMP.COM)
add_cpm_program_test(cpm_submit_missing_file "No 'SUB' File Present"
    -m 5000000 -d ${CPM_FIXTURES} ${CPM_FIXTURES}/cpm22/SUBMIT.COM X)
# DDT redirects the BDOS vector to itself; D100 dumps the loaded DUMP.COM.
add_cpm_program_test(cpm_ddt_load_and_dump "0300 0100.*0100 21 00 00 39 22 15 02 31"
    -m 5000000 -i "D100,10F\\rG0\\r" -d ${CPM_FIXTURES}/cpm22 ${CPM_FIXTURES}/cpm22/DDT.COM DUMP.COM)
# CP/M 3 utilities check the version and refuse to run unless cpm-run -3 is given.
add_cpm_program_test(cpm3_needs_version "Requires CP/M3"
    -m 5000000 -d ${CPM_FIXTURES} ${CPM_FIXTURES}/cpm3/DATE.COM)
add_cpm_program_test(cpm_bbcbasic_print "42"
    -m 50000000 -i "PRINT 6*7\\r*BYE\\r" ${CPM_FIXTURES}/bbcbasic/BBCBASIC.COM)

# Scenarios that write files: each runs in a fresh temporary drive folder.
foreach(scenario asm_load pip_copy stat_files ed_insert bbcbasic_files
        ccp_builtins ccp_programs ccp_submit ccp_bad_drive ccp_rebuild
        cpm3_utilities cpm3_files cpm3_rsx)
    add_test(NAME cpm_${scenario}
             COMMAND bash ${CPM_FIXTURES}/run_scenario.sh $<TARGET_FILE:cpm-run> ${scenario})
    set_tests_properties(cpm_${scenario} PROPERTIES TIMEOUT 60)
endforeach()
