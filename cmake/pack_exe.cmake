# Packs Release or MinSizeRel executables in place using tools/pack_pe.py and dfm-stub.
if(CONFIG STREQUAL "Release" OR CONFIG STREQUAL "MinSizeRel")
  execute_process(
    COMMAND "${PYTHON}" "${SCRIPT}" "${EXE}" "${STUB}" "${EXE}"
    RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "pack_pe.py failed with exit code ${rc}")
  endif()
endif()
