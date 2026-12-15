# Controllers and keyboard. Defines the toolkit's xbox_Input* functions, so it is
# an object library: those must win over the ones in xbox_input.lib.

# SDL reads the DualSense. Only its gamepad code, linked in, so there is no DLL.
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
foreach(part AUDIO VIDEO GPU RENDER CAMERA HAPTIC SENSOR POWER DIALOG TRAY)
    set(SDL_${part} OFF CACHE BOOL "" FORCE)
endforeach()
add_subdirectory(${CMAKE_SOURCE_DIR}/external/SDL ${CMAKE_BINARY_DIR}/SDL EXCLUDE_FROM_ALL)

add_library(raw2_input OBJECT raw2_input.c dualsense.c)
target_include_directories(raw2_input PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${XBOXRECOMP_DIR}/src/input)
target_link_libraries(raw2_input PUBLIC xboxrecomp xinput SDL3::SDL3-static)
