cmake_minimum_required(VERSION 3.20)
project(ardvark-backend LANGUAGES CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "ardvark-win builds for Windows x64 only")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

file(GLOB_RECURSE external_sources CONFIGURE_DEPENDS
    "src/exps/external/src/*.cpp"
    "src/api/*.cpp"
)

set(imgui_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")

# Proxima Soft Bold (Ardvark ESP name font) is embedded as RCDATA resource 101.
set(ARDVARK_ESP_FONT "${CMAKE_CURRENT_SOURCE_DIR}/src/exps/external/src/overlay/ProximaSoft-Bold.ttf")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/exps/external/src/overlay/fonts.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/ardvark_fonts.rc"
    @ONLY
)

add_executable(ardvark-backend
    main.cpp
    ${external_sources}
    "${CMAKE_CURRENT_BINARY_DIR}/ardvark_fonts.rc"
    src/config.cpp
    src/memory/memory.cpp
    src/memory/hooks.cpp
    src/memory/instance.cpp
    src/memory/tasks/win.cpp
    src/roblox/game.cpp
    src/roblox/http.cpp
    src/roblox/reflection.cpp
    src/roblox/rtti.cpp
    src/roblox/services.cpp
    src/remote/hooks.cpp
    src/remote/read.cpp
    src/remote/enum.cpp
    src/remote/write.cpp
    src/remote/win/monitor.cpp
    "${imgui_dir}/imgui.cpp"
    "${imgui_dir}/imgui_draw.cpp"
    "${imgui_dir}/imgui_tables.cpp"
    "${imgui_dir}/imgui_widgets.cpp"
    "${imgui_dir}/backends/imgui_impl_win32.cpp"
    "${imgui_dir}/backends/imgui_impl_dx11.cpp"
)

target_include_directories(ardvark-backend PRIVATE
    src/exps/external/src
    include
    src
    src/update
    deps/httplib
    "${imgui_dir}"
    "${imgui_dir}/backends"
)

target_compile_definitions(ardvark-backend PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
    UNICODE
    _UNICODE
    ARDVARK_FONTS="${CMAKE_CURRENT_SOURCE_DIR}/../frontend/src/assets/fonts"
)

if(MSVC)
    target_compile_options(ardvark-backend PRIVATE /utf-8 /EHsc /MP /W3 /wd4244 /wd4267 /wd4305 /wd4996)
    target_compile_definitions(ardvark-backend PRIVATE _HAS_STD_BYTE=0)
endif()

target_link_libraries(ardvark-backend PRIVATE
    d3d11 dxgi d3dcompiler dwmapi winhttp winmm ws2_32 crypt32 uuid ole32 shell32 gdi32 user32 advapi32
)

set_target_properties(ardvark-backend PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
)

add_custom_command(TARGET ardvark-backend POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/config.jsonc"
        "${CMAKE_BINARY_DIR}/bin/config.jsonc"
    COMMENT "Copying config.jsonc next to the backend"
)
