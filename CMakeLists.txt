cmake_minimum_required(VERSION 3.21)
project(dio_file_manager C RC)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE MinSizeRel)
endif()
if(MSVC)
  string(REPLACE "/O2" "/O1 /Os" CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")
endif()

include(FetchContent)
set(CUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CUI_TEXT_SHAPING ON CACHE BOOL "" FORCE)
# Text uses Windows fonts; retain only Lucide from CUI's embedded fonts.
set(CUI_DEFAULT_FONTS OFF CACHE BOOL "" FORCE)
# CUI is pinned in cmake/cui-pin.cmake, which tools/update_cui.py writes: omid3098's fork of yappologistic/CUI, branch dfm-rtl-input
# (upstream plus pull request #12, right-to-left text fields). Move CUI only with `python tools/update_cui.py <upstream-commit>`;
# a hand edit to upstream drops the Persian text box fix. See docs/architecture.md.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/cui-pin.cmake)
set(DFM_CUI_FORK "https://github.com/omid3098/CUI-yappologistic.git")
FetchContent_Declare(cui GIT_REPOSITORY ${DFM_CUI_REPOSITORY} GIT_TAG ${DFM_CUI_COMMIT})
FetchContent_MakeAvailable(cui)
# Stops a CUI without the right-to-left text field editing before it builds an app that types Persian wrong.
file(STRINGS ${cui_SOURCE_DIR}/src/cui_textedit.c DFM_CUI_RTL LIMIT_COUNT 1 REGEX "cui__paint_edit_shaped")
if(NOT DFM_CUI_RTL)
  if(NOT DFM_CUI_REPOSITORY STREQUAL DFM_CUI_FORK)
    message(FATAL_ERROR "cmake/cui-pin.cmake points CUI at ${DFM_CUI_REPOSITORY}, not at the fork ${DFM_CUI_FORK}, and that CUI "
      "lacks right-to-left text field editing (function cui__paint_edit_shaped in src/cui_textedit.c), so Persian typed into the "
      "text boxes would draw unjoined and left to right. Do not edit the pin by hand. Run: python tools/update_cui.py <upstream-commit>")
  endif()
  message(FATAL_ERROR "The CUI at ${cui_SOURCE_DIR} lacks right-to-left text field editing (function cui__paint_edit_shaped in "
    "src/cui_textedit.c), so Persian typed into the text boxes would draw unjoined and left to right. Do not edit the pin by hand. "
    "Run: python tools/update_cui.py <upstream-commit>, which rebases the fork's branch dfm-rtl-input onto that commit, pushes it "
    "and writes cmake/cui-pin.cmake.")
endif()

file(GLOB DFM_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.c)
# The .rc embeds the icon (resource id 1: CUI loads it as the window class icon).
add_executable(dio-file-manager-raw ${DFM_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/src/dio-file-manager.rc)
set_target_properties(dio-file-manager-raw PROPERTIES
  OUTPUT_NAME "dio-file-manager"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/raw"
  PDB_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(dio-file-manager-raw PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
set(DFM_LOCAL_UPDATE_FEED "" CACHE STRING "Loopback-only local bootstrap feed (never for releases)")
if(DFM_LOCAL_UPDATE_FEED)
  target_compile_definitions(dio-file-manager-raw PRIVATE "DFM_LOCAL_UPDATE_FEED=L\"${DFM_LOCAL_UPDATE_FEED}\"")
endif()
set(DFM_RELEASE_VERSION "" CACHE STRING "Release tag selected by the release workflow")
add_custom_target(dfm-version
  COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR} -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/dfm-version.h
          -DRELEASE_VERSION=${DFM_RELEASE_VERSION} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.cmake
  BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/dfm-version.h VERBATIM)
add_dependencies(dio-file-manager-raw dfm-version)
target_include_directories(dio-file-manager-raw PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
# The file views use the pinned CUI internals for their row layout, popup input and sidebar hit strip.
# The internal context layout must match the text-shaping build of CUI.
set_source_files_properties(src/ui_ctxmenu.c src/ui_chrome.c src/ui_list.c src/ui_update.c src/ui_dialog.c src/ui_motion.c PROPERTIES INCLUDE_DIRECTORIES ${cui_SOURCE_DIR}/src
  COMPILE_DEFINITIONS CUI_TEXT_SHAPING)
target_compile_definitions(dio-file-manager-raw PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(dio-file-manager-raw PRIVATE cui::cui shell32 ole32 oleaut32 uuid shlwapi propsys advapi32 comctl32 dwmapi setupapi cfgmgr32 winhttp bcrypt)
# Whole-program optimization keeps the app and CUI inside the sub-300 KB budget for both Release and MinSizeRel.
set(DFM_SHIP "$<OR:$<CONFIG:MinSizeRel>,$<CONFIG:Release>>")
set_property(TARGET dio-file-manager-raw cui PROPERTY INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL TRUE)
set_property(TARGET dio-file-manager-raw cui PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
target_compile_options(dio-file-manager-raw PRIVATE /Gw /Gy /GF /Zc:inline $<${DFM_SHIP}:/Ob2> $<${DFM_SHIP}:/Oi> $<${DFM_SHIP}:/Zi> $<${DFM_SHIP}:/FS>)
# These inlining levels help keep the shipping executable within the size cap.
set_property(SOURCE src/main.c src/ui_motion.c APPEND PROPERTY COMPILE_OPTIONS $<${DFM_SHIP}:/Ob0>)
target_compile_options(cui PRIVATE /Gw /Gy /GF /Zc:inline $<${DFM_SHIP}:/Ob0> $<${DFM_SHIP}:/Oi> $<${DFM_SHIP}:/Zi> $<${DFM_SHIP}:/FS>)
# Delay-load heavy shell, graphics, network, and device DLLs so CLI commands and startup skip unused loaders.
target_link_options(dio-file-manager-raw PRIVATE
  /IGNORE:4199
  /DELAYLOAD:shell32.dll /DELAYLOAD:ole32.dll /DELAYLOAD:oleaut32.dll /DELAYLOAD:shlwapi.dll
  /DELAYLOAD:comctl32.dll /DELAYLOAD:dwmapi.dll /DELAYLOAD:setupapi.dll /DELAYLOAD:cfgmgr32.dll
  /DELAYLOAD:winhttp.dll /DELAYLOAD:bcrypt.dll /DELAYLOAD:opengl32.dll
  $<${DFM_SHIP}:/DEBUG:FULL> $<${DFM_SHIP}:/PDBALTPATH:dio-file-manager.pdb> $<${DFM_SHIP}:/NOCOFFGRPINFO> $<${DFM_SHIP}:/EMITTOOLVERSIONINFO:NO> $<${DFM_SHIP}:/INCREMENTAL:NO> $<${DFM_SHIP}:/OPT:REF> $<${DFM_SHIP}:/OPT:ICF=10>)
cui_app_target(dio-file-manager-raw)

find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_subdirectory(src/stub)

if(CMAKE_CONFIGURATION_TYPES)
  set(DFM_PACKED_EXE "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/dio-file-manager.exe")
else()
  set(DFM_PACKED_EXE "${CMAKE_CURRENT_BINARY_DIR}/dio-file-manager.exe")
endif()

set(DFM_STAGE_EXE "${DFM_PACKED_EXE}.stage")

# Pack Release and MinSizeRel executables with explicit dependencies and enforce the sub-300 KB budget.
add_custom_command(
  OUTPUT "${DFM_PACKED_EXE}"
  COMMAND ${CMAKE_COMMAND} -DCONFIG=$<CONFIG> -DPYTHON=${Python3_EXECUTABLE}
          -DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_pe.py
          -DIN_EXE=$<TARGET_FILE:dio-file-manager-raw>
          -DOUT_EXE=${DFM_STAGE_EXE}
          -DFINAL_EXE=${DFM_PACKED_EXE}
          -DSTUB=$<TARGET_FILE:dfm-stub>
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_exe.cmake
  COMMAND ${CMAKE_COMMAND} -DEXE=${DFM_STAGE_EXE} -DCONFIG=$<CONFIG>
          -DMAX_BYTES=299999 -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/size_check.cmake
  COMMAND ${CMAKE_COMMAND} -E rename ${DFM_STAGE_EXE} ${DFM_PACKED_EXE}
  DEPENDS dio-file-manager-raw dfm-stub
          "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_pe.py"
          "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_exe.cmake"
          "${CMAKE_CURRENT_SOURCE_DIR}/cmake/size_check.cmake"
  COMMENT "Building dio-file-manager.exe"
  VERBATIM)
add_custom_target(dio-file-manager ALL DEPENDS "${DFM_PACKED_EXE}")

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt)
  enable_testing()
  add_subdirectory(tests)
endif()
