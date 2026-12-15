# Controllers and keyboard. Defines the toolkit's xbox_Input* functions, so it is
# an object library: those must win over the ones in xbox_input.lib.
add_library(raw2_input OBJECT raw2_input.c)
target_include_directories(raw2_input PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${XBOXRECOMP_DIR}/src/input)
target_link_libraries(raw2_input PUBLIC xboxrecomp xinput)
