cmake_minimum_required(VERSION 3.16)
project(OpenCOMAL LANGUAGES CXX)

include(GNUInstallDirs)

enable_testing()

# Third-party CPU emulation dependencies used by the IDE Z80 backend.
set(Z80_SHARED_LIBS NO CACHE BOOL "Build Z80 as a static library" FORCE)
set(Z80_WITH_EXECUTE YES CACHE BOOL "Enable Z80 execute loop" FORCE)
set(Z80_WITH_FULL_IM0 YES CACHE BOOL "Enable full IM0 behavior" FORCE)
set(Z80_WITH_IM0_RETX_NOTIFICATIONS YES CACHE BOOL "Enable RETI/RETN IM0 notifications" FORCE)
set(Z80_WITH_Q YES CACHE BOOL "Enable Z80 Q flag behavior" FORCE)
set(Z80_WITH_ZILOG_NMOS_LD_A_IR_BUG YES CACHE BOOL "Enable NMOS LD A,{I|R} bug behavior" FORCE)
set(ENABLE_LUA OFF CACHE BOOL "Disable sjasmplus Lua support in OpenCOMAL" FORCE)
set(ADD_UNIT_TESTS OFF CACHE BOOL "Disable sjasmplus embedded unit tests in OpenCOMAL" FORCE)

add_subdirectory(third_party/Zeta)
add_subdirectory(third_party/Z80)
add_subdirectory(third_party/sjasmplus)

add_subdirectory(libcomal-parser)

add_subdirectory(libcomal-runtime)
add_subdirectory(libcomal-cpm)
add_subdirectory(libcomal-gsx)

add_subdirectory(libcomal-graphics)
 
add_subdirectory(libcomal-sound)

add_subdirectory(comal-lsp)
add_subdirectory(comal-ide)

# ── Integration test: run all COMAL test programs ────────────────────
add_test(
  NAME comal_programs
  COMMAND bash ${CMAKE_SOURCE_DIR}/tests/run_tests.sh
          $<TARGET_FILE:comal-run>
)
set_tests_properties(comal_programs PROPERTIES TIMEOUT 300)

# Validate human-editable keyword docs file syntax (tab-separated format).
add_test(
  NAME keyword_docs_format
  COMMAND bash ${CMAKE_SOURCE_DIR}/tests/validate_comal_keyword_docs.sh
          ${CMAKE_SOURCE_DIR}/docs/comal-keyword-docs.tsv
)

# Install built executables so CPack can produce DEB/RPM packages
install(TARGETS cpm-run
  RUNTIME DESTINATION bin
)
install(TARGETS comal-run
  RUNTIME DESTINATION bin
)
install(TARGETS comal-lsp
  RUNTIME DESTINATION bin
)
install(TARGETS comal-ide
  RUNTIME DESTINATION bin
)
install(TARGETS comal-parse-cli comal-ast-demo
  RUNTIME DESTINATION bin
)

# Desktop integration: install .desktop and icon so packages create start-menu entries
install(FILES ${CMAKE_SOURCE_DIR}/packaging/desktop/comal-ide.desktop
  DESTINATION share/applications
)
install(FILES ${CMAKE_SOURCE_DIR}/packaging/icons/comal-ide.svg
  DESTINATION share/icons/hicolor/scalable/apps
)

# Install externally editable keyword help docs for packaged environments.
install(FILES ${CMAKE_SOURCE_DIR}/docs/comal-keyword-docs.tsv
  DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/opencomal
)

# CPack packaging configuration: DEB and RPM
include(InstallRequiredSystemLibraries)
set(CPACK_PACKAGE_NAME "OpenCOMAL")
set(CPACK_PACKAGE_VENDOR "OpenCOMAL Project")
set(CPACK_PACKAGE_CONTACT "maintainer@example.com")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "COMAL interpreter and tools")
if(NOT DEFINED CPACK_PACKAGE_VERSION)
  set(CPACK_PACKAGE_VERSION "0.0.1")
endif()
set(CPACK_GENERATOR "DEB;RPM")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "maintainer@example.com")
# Runtime package dependencies (adjust as appropriate for target distros)
# Debian/DEB: match entries in docs/PROJECT_STATUS.md (may be runtime package names)
set(CPACK_DEBIAN_PACKAGE_DEPENDS
    qt6-base
    qt6-svg
  qt6-multimedia
    libqscintilla2-qt6
  libqtermwidget6-2
    libncurses6
    readline)

# Recommend FluidSynth and a common soundfont package for MIDI playback
# Add fluidsynth to runtime dependencies and recommend a soundfont package
list(APPEND CPACK_DEBIAN_PACKAGE_DEPENDS fluidsynth)
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS
    fluid-soundfont-gm)

# RPM: use common Fedora package names
# CPACK_RPM_PACKAGE_REQUIRES doesn't work properly with lists, so use SPEC_MORE_DEFINE
set(CPACK_RPM_SPEC_MORE_DEFINE
    "Requires: qt6-qtbase
Requires: qt6-qtsvg
Requires: qscintilla-qt6
Requires: qtermwidget
Requires: ncurses
Requires: readline")
set(CPACK_RPM_SPEC_MORE_DEFINE "${CPACK_RPM_SPEC_MORE_DEFINE}\nRequires: fluidsynth\nSuggests: fluid-soundfont-gm")
set(CPACK_RPM_PACKAGE_LICENSE "GPL-3.0-or-later")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/legacy/doc/LICENSE")
set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}")
include(CPack)
