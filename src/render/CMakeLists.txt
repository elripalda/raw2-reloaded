# Direct3D 11 renderer: an Nv2aBackend for the toolkit's pushbuffer executor.
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../external/imgui)

add_library(raw2_render STATIC
    render_settings.cpp renderer.cpp scene.cpp textures.cpp present.cpp
    ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp ${IMGUI_DIR}/backends/imgui_impl_win32.cpp)
target_compile_features(raw2_render PUBLIC cxx_std_17)
target_include_directories(raw2_render
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${XBOXRECOMP_DIR}/src/kernel
    PRIVATE ${IMGUI_DIR} ${IMGUI_DIR}/backends)
target_link_libraries(raw2_render PUBLIC d3d11 dxgi dxguid d3dcompiler windowscodecs ole32 user32 gdi32 dwmapi)
if(MSVC)
    target_compile_definitions(raw2_render PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(raw2_render PRIVATE /W3 /utf-8)
endif()
