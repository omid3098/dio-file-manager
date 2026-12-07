# CRT-less, position-independent W^X PE32+ section decompressor stub embedded by tools/pack_pe.py.
# Strip runtime-check / debug-CRT flags locally so Debug and RelWithDebInfo builds succeed cleanly.
foreach(_var CMAKE_C_FLAGS CMAKE_C_FLAGS_DEBUG CMAKE_C_FLAGS_RELWITHDEBINFO CMAKE_C_FLAGS_RELEASE CMAKE_C_FLAGS_MINSIZEREL)
  if(DEFINED ${_var})
    string(REGEX REPLACE "(^| )/(RTC[A-Za-z0-9]*|M[DT]d?|Od|O2|Zi|ZI|Ob0)( |$)" " " ${_var} "${${_var}}")
  endif()
endforeach()

add_executable(dfm-stub stub.c)
target_compile_options(dfm-stub PRIVATE /O1 /Os /Ob0 /GS- /Oi- /Gy /Zl /W4)
target_link_options(dfm-stub PRIVATE /NODEFAULTLIB /SUBSYSTEM:WINDOWS /ENTRY:stub_entry
  /MERGE:.stbd=.text /OPT:REF /OPT:ICF /DEBUG:NONE /INCREMENTAL:NO)
set_target_properties(dfm-stub PROPERTIES
  INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL FALSE
  INTERPROCEDURAL_OPTIMIZATION_RELEASE FALSE)
