# Enforces MAX_BYTES on Release and MinSizeRel builds as an active working size budget
# (tripwire, not a permanent freeze). Exhaust smaller designs first; raise MAX_BYTES in
# CMakeLists.txt only by an explicit maintainer decision when no viable smaller path remains.
if(CONFIG STREQUAL "Release" OR CONFIG STREQUAL "MinSizeRel")
  file(SIZE "${EXE}" size)
  message(STATUS "dio-file-manager.exe is ${size} bytes (working budget ${MAX_BYTES})")
  if(size GREATER MAX_BYTES)
    math(EXPR over "${size} - ${MAX_BYTES}")
    file(REMOVE "${EXE}")
    message(FATAL_ERROR
      "dio-file-manager.exe is ${size} bytes (${over} bytes over the ${MAX_BYTES}-byte working budget). "
      "Do not raise MAX_BYTES just to make a build pass: exhaust smaller designs first. "
      "If a feature has practically no viable smaller implementation left, bring the measured "
      "byte cost and alternatives tried for an explicit maintainer decision before changing MAX_BYTES in CMakeLists.txt.")
  endif()
endif()
