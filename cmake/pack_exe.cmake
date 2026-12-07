# Packs Release or MinSizeRel executables using tools/pack_pe.py and dfm-stub; copies other configs unchanged.
get_filename_component(OUT_DIR "${OUT_EXE}" DIRECTORY)
file(MAKE_DIRECTORY "${OUT_DIR}")
if(CONFIG STREQUAL "Release" OR CONFIG STREQUAL "MinSizeRel")
  execute_process(
    COMMAND "${PYTHON}" "${SCRIPT}" "${IN_EXE}" "${STUB}" "${OUT_EXE}"
    RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "pack_pe.py failed with exit code ${rc}")
  endif()
else()
  file(COPY_FILE "${IN_EXE}" "${OUT_EXE}")
endif()
