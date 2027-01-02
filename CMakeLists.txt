cmake_minimum_required(VERSION 3.20)
project(Aetherium VERSION 0.1.0 LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "Aetherium is a native DirectX 12 Windows DLL and must be built on Windows (x64).")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Aetherium targets 64-bit Windows only. Configure with -A x64.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # MASM x64 stubs for mid-function (register-preserving) detours.
    enable_language(ASM_MASM)
endif()

# One predictable output location for every generator and configuration:
#   <build>/bin/Aetherium.dll
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${cfg} "${CMAKE_BINARY_DIR}/bin")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${cfg} "${CMAKE_BINARY_DIR}/bin")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${cfg} "${CMAKE_BINARY_DIR}/lib")
endforeach()

include(FetchContent)

# MinHook v1.3.4 declares cmake_minimum_required(VERSION 3.0...3.5), which
# CMake 4.x rejects unless the policy floor is lifted for its subproject.
if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.0)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "Minimum policy version for fetched dependencies" FORCE)
endif()

# ---------------------------------------------------------------------------
# Dependencies (CMake FetchContent only - no git submodules)
# ---------------------------------------------------------------------------
set(AETHERIUM_IMGUI_TAG "v1.91.8" CACHE STRING "Pinned Dear ImGui tag")
set(AETHERIUM_MINHOOK_TAG "v1.3.4" CACHE STRING "Pinned MinHook tag")

FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG ${AETHERIUM_IMGUI_TAG}
    GIT_SHALLOW TRUE
    GIT_PROGRESS TRUE
)
FetchContent_Declare(minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG ${AETHERIUM_MINHOOK_TAG}
    GIT_SHALLOW TRUE
    GIT_PROGRESS TRUE
)

FetchContent_MakeAvailable(imgui minhook)

# ---------------------------------------------------------------------------
# Dear ImGui (core + Win32 platform backend + DirectX 12 renderer backend)
# ---------------------------------------------------------------------------
add_library(aetherium_imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp"
)
target_include_directories(aetherium_imgui PUBLIC
    "${imgui_SOURCE_DIR}"
    "${imgui_SOURCE_DIR}/backends"
)
target_compile_definitions(aetherium_imgui PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
set_target_properties(aetherium_imgui PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# Aetherium.dll
# ---------------------------------------------------------------------------
add_library(Aetherium SHARED
    src/dllmain.cpp
    src/log.cpp
    src/hooks.cpp
    src/overlay.cpp
    src/render/motion_blur.cpp
    src/input.cpp
    src/input_hooks.cpp
    src/ui.cpp
    src/ui_font_data.cpp
    src/logo_data.cpp
    src/armour_icons.cpp
    src/armorhud_atlas.cpp
    src/config.cpp
    src/mc/sdk.cpp
    src/mc/module.cpp
    src/mc/bedrock.cpp
    src/mc/modules/modules.cpp
    src/mc/modules/java_zoom.cpp
    src/mc/modules/freelook.cpp
    src/mc/modules/toggle_sprint.cpp
    src/mc/modules/ping_coordinates.cpp
    src/mc/modules/better_hunger.cpp
    src/sdk/block_outlines.cpp
    src/sdk/block_outlines_stub.asm
    src/sdk/crosshair.cpp
    src/sdk/fullbright.cpp
    src/sdk/tnt_timer.cpp
    src/sdk/combo_counter.cpp
    src/sdk/java_chat.cpp
    src/sdk/java_chat/chat_config.cpp
    src/sdk/java_chat/chat_formatter.cpp
    src/sdk/java_chat/chat_history.cpp
    src/sdk/java_chat/command_suggestions.cpp
    src/sdk/fps_boost.cpp
)

target_include_directories(Aetherium PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/sdk/java_chat")
target_compile_definitions(Aetherium PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(Aetherium PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive- /utf-8 /EHsc /MP>
)

# Graphics stack: strictly native DirectX 12. No Direct2D, no DirectWrite,
# no D3D11On12, and no other graphics libraries are linked.
target_link_libraries(Aetherium PRIVATE
    aetherium_imgui
    minhook
    version
    d3d12
    dxgi
    d3dcompiler
    windowscodecs
    ole32
)

set_target_properties(Aetherium PROPERTIES
    OUTPUT_NAME "Aetherium"
    PREFIX ""
    SUFFIX ".dll"
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)
