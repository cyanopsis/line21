# Stops the build if the firmware does not fit in one firmware half. Called from CMakeLists.txt.
file(SIZE "${BIN}" size)
if (size GREATER MAX)
    message(FATAL_ERROR "line21.bin is ${size} bytes, more than one firmware half (${MAX} bytes)")
endif()
message(STATUS "line21.bin: ${size} of ${MAX} bytes")
