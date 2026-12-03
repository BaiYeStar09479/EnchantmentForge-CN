# Shared CommonLibSSE-NG setup for Skyrim 1.5.97 - 1.7.104 (alandtse's maintained NG fork).
# Included by Hotkey Central, Item Forge and Enchantment Forge.
# Expects spdlog and rapidcsv to be set up already (see each project's CMakeLists).

set(SKSE_DEPS_DIR "${CMAKE_CURRENT_LIST_DIR}")

# DirectXTK: CommonLibSSE-NG only needs its headers here (SimpleMath types in a few
# headers). An interface target avoids building the whole library and its shaders.
if(NOT TARGET Microsoft::DirectXTK)
    add_library(Microsoft::DirectXTK INTERFACE IMPORTED GLOBAL)
    set_target_properties(Microsoft::DirectXTK PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${SKSE_DEPS_DIR}/directxtk/Inc")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/cmake-find/directxtkConfig.cmake" "set(directxtk_FOUND TRUE)\n")
list(APPEND CMAKE_PREFIX_PATH "${CMAKE_BINARY_DIR}/cmake-find")

set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
set(SKSE_SUPPORT_XBYAK OFF CACHE BOOL "" FORCE)

add_subdirectory("${SKSE_DEPS_DIR}/commonlibsse-ng" "${CMAKE_BINARY_DIR}/commonlibsse-ng" EXCLUDE_FROM_ALL)
