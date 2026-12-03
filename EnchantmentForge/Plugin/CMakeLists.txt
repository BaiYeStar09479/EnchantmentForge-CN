cmake_minimum_required(VERSION 3.21)

project(
    EnchantmentForge
    VERSION 1.4.0
    LANGUAGES CXX
)

# ★★★ 关键修复：只保留宽字符到 UTF-8 的转换支持，移除导致冲突的 SPDLOG_WCHAR_FILENAMES ★★★
add_compile_definitions(SPDLOG_WCHAR_TO_UTF8_SUPPORT)

# ★★★ 防止导出依赖死锁报错 ★★★
set(CMAKE_SKIP_INSTALL_RULES ON)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Statically link the MSVC runtime so the DLL does not require any
# Visual C++ Redistributable to be installed (avoids "DLL not suitable" load failures).
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)

# -----------------------------------------------------------------------
# 1. Fetch Dear ImGui
# -----------------------------------------------------------------------
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.91.8
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(imgui)

add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
)
target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)

# -----------------------------------------------------------------------
# 2. Fetch spdlog & rapidcsv (Dependencies for CommonLibSSE-NG)
# -----------------------------------------------------------------------
set(SPDLOG_INSTALL OFF CACHE BOOL "" FORCE)

# 拉取外部 fmt，解决 spdlog 自带 fmt 与 CommonLibSSE-NG 的版本冲突
FetchContent_Declare(
    fmt
    GIT_REPOSITORY https://github.com/fmtlib/fmt.git
    GIT_TAG        12.1.0
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(fmt)

set(SPDLOG_FMT_EXTERNAL ON CACHE BOOL "" FORCE)

# ★★★ 关键：让 spdlog 在构建时开启宽字符支持，它会自动将宏传递给链接它的目标 ★★★
set(SPDLOG_WCHAR_SUPPORT ON CACHE BOOL "" FORCE)

FetchContent_Declare(
    spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG        v1.16.0
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(spdlog)

file(WRITE "${CMAKE_BINARY_DIR}/cmake-find/spdlogConfig.cmake" "
set(spdlog_FOUND TRUE)
")
list(APPEND CMAKE_PREFIX_PATH "${CMAKE_BINARY_DIR}/cmake-find")

FetchContent_Declare(
    rapidcsv
    GIT_REPOSITORY https://github.com/d99kris/rapidcsv.git
    GIT_TAG        v8.84
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(rapidcsv)

list(APPEND CMAKE_INCLUDE_PATH "${rapidcsv_SOURCE_DIR}/src")
set(RAPIDCSV_INCLUDE_DIRS "${rapidcsv_SOURCE_DIR}/src" CACHE PATH "" FORCE)

# -----------------------------------------------------------------------
# 3. CommonLibSSE-NG (alandtse's maintained fork: Skyrim 1.5.97 - 1.7.104)
# -----------------------------------------------------------------------
include("${CMAKE_CURRENT_SOURCE_DIR}/../../_skse_deps/commonlib17.cmake")

# -----------------------------------------------------------------------
# 4. Source files
# -----------------------------------------------------------------------
set(SOURCES
    src/main.cpp
    src/UI/ForgeWindow.cpp
    src/UI/MenuFrameworkPage.cpp
    src/UI/D3D11Hook.cpp
    src/State/ForgeState.cpp
    src/Hotkey/HotkeyManager.cpp
    src/Papyrus/PapyrusBridge.cpp
)

add_library(${PROJECT_NAME} SHARED ${SOURCES})

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
    ${rapidcsv_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../../_skse_deps/skse-menu-framework
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    CommonLibSSE::CommonLibSSE
    imgui
    spdlog::spdlog
    $<BUILD_INTERFACE:fmt::fmt>
    d3d11
    dxgi
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    OUTPUT_NAME "EnchantmentForge"
    SUFFIX ".dll"
)

# Strip the local build path (e.g. C:\Users\<name>\...) from file names embedded in the DLL
# by log/assert macros. Paths are trimmed relative to the project's parent folder.
get_filename_component(EF_TRIM_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
# No trailing backslash: "...\\" before a closing quote would escape it on the command line
file(TO_NATIVE_PATH "${EF_TRIM_ROOT}" EF_TRIM_ROOT_NATIVE)

# the new CommonLibSSE-NG pulls in windows.h: keep std::min / std::max usable
target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX)

target_compile_options(${PROJECT_NAME} PRIVATE
    /utf-8
    /permissive-
    "/d1trimfile:${EF_TRIM_ROOT_NATIVE}"
)
target_compile_options(CommonLibSSE PRIVATE "/d1trimfile:${EF_TRIM_ROOT_NATIVE}")

# -----------------------------------------------------------------------
# 5. Post-build deployment
# -----------------------------------------------------------------------
set(MO2_PLUGIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../SKSE/Plugins")
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${MO2_PLUGIN_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:${PROJECT_NAME}>"
        "${MO2_PLUGIN_DIR}/$<TARGET_FILE_NAME:${PROJECT_NAME}>"
    COMMENT "Deploying EnchantmentForge.dll -> SKSE/Plugins"
)