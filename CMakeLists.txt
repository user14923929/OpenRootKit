cmake_minimum_required(VERSION 3.22)
project(OpenRootKit VERSION 0.1.0 LANGUAGES C)

# ─── Options ─────────────────────────────────────────────────────────
option(ORK_DEBUG   "Enable debug logging"          OFF)
option(ORK_ASAN    "Build with AddressSanitizer"   OFF)

# ─── Toolchain requirements ──────────────────────────────────────────
# Use the Android NDK toolchain file:
#   cmake -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
#         -DANDROID_ABI=arm64-v8a \
#         -DANDROID_PLATFORM=android-26 \
#         -B build && cmake --build build

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# ─── Compile flags ───────────────────────────────────────────────────
add_compile_options(
    -Wall -Wextra -Werror
    -Wno-unused-parameter
    -D_GNU_SOURCE
    -DANDROID
    -DORK_VERSION_STR="${PROJECT_VERSION}"
)

if(ORK_DEBUG)
    add_compile_options(-DDEBUG -g -O0)
else()
    add_compile_options(-DNDEBUG -O2 -ffunction-sections -fdata-sections)
    add_link_options(-Wl,--gc-sections)
endif()

if(ORK_ASAN)
    add_compile_options(-fsanitize=address)
    add_link_options(-fsanitize=address)
endif()

include_directories(include)

# ─── Static libraries ────────────────────────────────────────────────
add_library(ork_common STATIC
    src/common/log.c
    src/common/ipc.c
)
target_link_libraries(ork_common log)

add_library(ork_policy STATIC
    src/policy/policy.c
)
target_link_libraries(ork_policy ork_common)

# ─── init_patch (must be fully static) ───────────────────────────────
add_executable(init_patch src/init_patch/init_patch.c)
target_link_libraries(init_patch ork_common -static)
set_target_properties(init_patch PROPERTIES
    LINK_FLAGS "-static"
)

# ─── rootd (fully static) ────────────────────────────────────────────
add_executable(rootd src/rootd/rootd.c)
target_link_libraries(rootd ork_common ork_policy pthread -static)
set_target_properties(rootd PROPERTIES
    LINK_FLAGS "-static"
)

# ─── su ──────────────────────────────────────────────────────────────
add_executable(su src/su/su.c)
target_link_libraries(su ork_common)

# ─── sudo ────────────────────────────────────────────────────────────
add_executable(sudo src/sudo/sudo.c)
target_link_libraries(sudo ork_common)

# ─── Install targets ─────────────────────────────────────────────────
install(TARGETS init_patch rootd su sudo
    RUNTIME DESTINATION bin
)
