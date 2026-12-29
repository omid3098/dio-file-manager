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
# Images are decoded with Windows WIC (src/imgdec.c), not stb_image.
set(CUI_STB_IMAGE OFF CACHE BOOL "" FORCE)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/cui-pin.cmake)
if(NOT DFM_CUI_REPOSITORY STREQUAL "https://github.com/yappologistic/CUI.git")
  message(FATAL_ERROR "The CUI pin must use upstream yappologistic/CUI. Run: python tools/update_cui.py")
endif()
FetchContent_Declare(cui GIT_REPOSITORY ${DFM_CUI_REPOSITORY} GIT_TAG ${DFM_CUI_COMMIT})
FetchContent_MakeAvailable(cui)
# Stops a CUI without the right-to-left text field editing before it builds an app that types Persian wrong.
file(STRINGS ${cui_SOURCE_DIR}/src/cui_textedit.c DFM_CUI_RTL LIMIT_COUNT 1 REGEX "cui__paint_edit_shaped")
if(NOT DFM_CUI_RTL)
  message(FATAL_ERROR "The CUI at ${cui_SOURCE_DIR} lacks right-to-left text field editing (function cui__paint_edit_shaped in "
    "src/cui_textedit.c). Run: python tools/update_cui.py and check any FETCHCONTENT_SOURCE_DIR_CUI override.")
endif()

# Dio creates opaque windows. Only CUI's opt-in backdrop presenter needs DirectComposition.
set_source_files_properties("${cui_SOURCE_DIR}/src/platform/cui_win32_composition.c"
  TARGET_DIRECTORY cui PROPERTIES HEADER_FILE_ONLY TRUE)
# Skip upstream CUI modules unreferenced by the app, tests, or active CUI units.
# Keep cui_charts, cui_instrument, cui_strings, and platform/cui_dialogs because
# active CUI translation units reference them (needed for Debug links and ICF parity).
set(DFM_CUI_UNUSED_SOURCES
  cui_actions cui_ai cui_canvas cui_chrome cui_code cui_creative cui_curves
  cui_data cui_devpanels cui_devtools cui_devviews cui_dials cui_diff
  cui_disclosure cui_dock cui_editor cui_emoji cui_extras cui_files cui_flame
  cui_graph cui_grid cui_hex cui_image cui_loading cui_markdown cui_media
  cui_month cui_motion cui_nodes cui_photo cui_pickers cui_planning cui_regex
  cui_social cui_terminal cui_timeline cui_tools cui_tour cui_treetable
  cui_viz cui_voice)
list(TRANSFORM DFM_CUI_UNUSED_SOURCES PREPEND "${cui_SOURCE_DIR}/src/")
list(TRANSFORM DFM_CUI_UNUSED_SOURCES APPEND ".c")
set_source_files_properties(${DFM_CUI_UNUSED_SOURCES}
  TARGET_DIRECTORY cui PROPERTIES HEADER_FILE_ONLY TRUE)
target_sources(cui PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/cui_opaque.c")
target_include_directories(cui PRIVATE "${cui_SOURCE_DIR}/src/platform")
# Keep the software renderer's dirty tiles, without the optional scroll-blit cache.
# CUI has no build switch for it. Specialize only the two guards in build-tree copies.
function(dfm_cui_scroll_source name guard)
  set(src "${cui_SOURCE_DIR}/src/${name}.c")
  set(dst "${CMAKE_CURRENT_BINARY_DIR}/${name}.c")
  get_filename_component(dir "${src}" DIRECTORY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
  file(READ "${src}" code)
  string(FIND "${code}" "${guard}" first)
  string(FIND "${code}" "${guard}" last REVERSE)
  if(first EQUAL -1 OR NOT first EQUAL last)
    message(FATAL_ERROR "Expected exactly one CUI scroll-blit guard in ${src}")
  endif()
  string(REPLACE "${guard}" "false && ${guard}" small "${code}")
  if(name STREQUAL "cui_layout")
    string(REPLACE "CUI_NF_SCROLL_Y | CUI_HIT_SWIPE" "CUI_NF_SCROLL_Y | (unsigned)CUI_HIT_SWIPE" small "${small}")
  endif()
  if(EXISTS "${dst}")
    file(READ "${dst}" existing)
  endif()
  if(NOT EXISTS "${dst}" OR NOT existing STREQUAL small)
    file(WRITE "${dst}" "${small}")
  endif()
  set_source_files_properties("${src}" TARGET_DIRECTORY cui PROPERTIES HEADER_FILE_ONLY TRUE)
  set_source_files_properties("${dst}" TARGET_DIRECTORY cui PROPERTIES INCLUDE_DIRECTORIES "${dir}")
  target_sources(cui PRIVATE "${dst}")
endfunction()
dfm_cui_scroll_source(render/cui_render_sw "dd->scroll_blit_count > 0")
dfm_cui_scroll_source(cui_layout "(n->flags & CUI_NF_SCROLL_Y) != 0 && !xf")
# WIC supplies cui_write_png. Rename the bundled implementation so /OPT:REF drops stb.
set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/render/cui_render_sw.c" TARGET_DIRECTORY cui
  APPEND PROPERTY COMPILE_DEFINITIONS cui_write_png=dfm_unused_stb_png)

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
set_source_files_properties(src/ui_ctxmenu.c src/ui_preview.c src/ui_chrome.c src/ui_list.c src/ui_update.c src/ui_dialog.c src/ui_motion.c PROPERTIES INCLUDE_DIRECTORIES ${cui_SOURCE_DIR}/src
  COMPILE_DEFINITIONS CUI_TEXT_SHAPING)
target_compile_definitions(dio-file-manager-raw PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(dio-file-manager-raw PRIVATE cui::cui shell32 ole32 oleaut32 uuid shlwapi propsys advapi32 comctl32 dwmapi setupapi cfgmgr32 winhttp bcrypt)
# Whole-program optimization keeps the app and CUI inside the sub-350 KB budget for both Release and MinSizeRel.
set(DFM_SHIP "$<OR:$<CONFIG:MinSizeRel>,$<CONFIG:Release>>")
set_property(TARGET dio-file-manager-raw cui PROPERTY INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL TRUE)
set_property(TARGET dio-file-manager-raw cui PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
target_compile_options(dio-file-manager-raw PRIVATE /Gw /Gy /GF /Zc:inline $<${DFM_SHIP}:/Ob2> $<${DFM_SHIP}:/Zi>)
# These inlining levels help keep the shipping executable within the size cap.
set_property(SOURCE src/main.c src/ui_motion.c APPEND PROPERTY COMPILE_OPTIONS $<${DFM_SHIP}:/Ob0>)
target_compile_options(cui PRIVATE /Gw /Gy /GF /Zc:inline $<${DFM_SHIP}:/Ob0> $<${DFM_SHIP}:/Oi> $<${DFM_SHIP}:/Zi>)

if(MSVC)
  # Include the guarded internal header before CUI's own quoted includes.
  target_include_directories(cui PRIVATE "${cui_SOURCE_DIR}/src")
  target_compile_options(cui PRIVATE "$<$<COMPILE_LANGUAGE:C>:/FI${CMAKE_CURRENT_SOURCE_DIR}/src/dfm_cui_internal.h>")
  # Only upstream textedit's local IME buffer capacity shadows a parameter.
  set_property(SOURCE "${cui_SOURCE_DIR}/src/cui_textedit.c" TARGET_DIRECTORY cui APPEND PROPERTY COMPILE_OPTIONS /wd4457)
  # MSBuild already runs the small test projects in parallel. Only split the two large projects.
  set_property(TARGET cui dio-file-manager-raw APPEND PROPERTY COMPILE_OPTIONS /FS)
  set(_dfm_msvc_mp_default "4")
  if(DEFINED ENV{DFM_MSVC_MP})
    set(_dfm_msvc_mp_default "$ENV{DFM_MSVC_MP}")
  endif()
  set(DFM_MSVC_MP "${_dfm_msvc_mp_default}" CACHE STRING
    "MSVC compiler processes per large project (2 to 65536, or OFF)")
  if(DFM_MSVC_MP MATCHES "^[1-9][0-9]*$" AND DFM_MSVC_MP GREATER_EQUAL 2 AND DFM_MSVC_MP LESS_EQUAL 65536)
    set_property(TARGET cui dio-file-manager-raw APPEND PROPERTY COMPILE_OPTIONS "/MP${DFM_MSVC_MP}")
  elseif(NOT DFM_MSVC_MP STREQUAL "OFF")
    message(FATAL_ERROR "DFM_MSVC_MP must be an integer from 2 to 65536 or OFF, got '${DFM_MSVC_MP}'")
  endif()
endif()

# Delay-load heavy shell, graphics, network, and device DLLs so CLI commands and startup skip unused loaders.
target_link_options(dio-file-manager-raw PRIVATE
  /IGNORE:4199 /MANIFEST:NO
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

# Pack Release and MinSizeRel executables with explicit dependencies and enforce the sub-350 KB budget.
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
          -DMAX_BYTES=349999 -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/size_check.cmake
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
