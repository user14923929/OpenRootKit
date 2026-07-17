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
)

# Pass version as a definition
add_compile_definitions(ORK_VERSION_STR="${PROJECT_VERSION}")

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

# ─── Find pthread ─────────────────────────────────────────────────────
# On Android NDK, pthread is part of libc — no separate -lpthread needed.
# On host Linux builds, we need it explicitly.
if(ANDROID)
    set(PTHREAD_LIB "")
else()
    set(PTHREAD_LIB pthread)
endif()

# ─── Static libraries ────────────────────────────────────────────────
add_library(ork_common STATIC
    src/common/log.c
    src/common/ipc.c
)
# log is the Android logging library; not needed on host builds
if(ANDROID)
    target_link_libraries(ork_common log)
endif()

add_library(ork_policy STATIC
    src/policy/policy.c
)
target_link_libraries(ork_policy ork_common)

# ─── init_patch ──────────────────────────────────────────────────────
# Must start before /system is mounted, so link only against libc.
# On Android, bionic is always statically available via the NDK's
# static CRT; on host we just build normally.
add_executable(init_patch src/init_patch/init_patch.c)
target_link_libraries(init_patch ork_common)
if(ANDROID)
    # Prefer PIE but fall back gracefully; no -static (unsupported with bionic)
    target_link_options(init_patch PRIVATE -Wl,--gc-sections)
endif()

# ─── rootd ───────────────────────────────────────────────────────────
add_executable(rootd src/rootd/rootd.c)
target_link_libraries(rootd ork_common ork_policy ${PTHREAD_LIB})
if(ANDROID)
    target_link_options(rootd PRIVATE -Wl,--gc-sections)
endif()

# ─── su ──────────────────────────────────────────────────────────────
add_executable(su src/su/su.c)
target_link_libraries(su ork_common)

# ─── sudo ────────────────────────────────────────────────────────────
add_executable(sudo src/sudo/sudo.c)
target_link_libraries(sudo ork_common)

# ─── Strip release binaries ──────────────────────────────────────────
if(NOT ORK_DEBUG AND ANDROID)
    foreach(tgt init_patch rootd su sudo)
        add_custom_command(TARGET ${tgt} POST_BUILD
            COMMAND ${CMAKE_STRIP} --strip-unneeded $<TARGET_FILE:${tgt}>
            COMMENT "Stripping ${tgt}"
        )
    endforeach()
endif()

# ─── Install targets ─────────────────────────────────────────────────
install(TARGETS init_patch rootd su sudo
    RUNTIME DESTINATION bin
)