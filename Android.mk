# OpenRootKit - Android.mk
# Build with: mm (from AOSP tree) or ndk-build
#
# Produces:
#   init_patch   - init shim binary (statically linked)
#   rootd        - root daemon (statically linked)
#   su           - su binary
#   sudo         - sudo binary

LOCAL_PATH := $(call my-dir)

# ─── Common compile flags ────────────────────────────────────────────
ORK_CFLAGS := \
    -Wall \
    -Wextra \
    -Werror \
    -Wno-unused-parameter \
    -D_GNU_SOURCE \
    -DANDROID \
    -I$(LOCAL_PATH)/include

# ─── common/log.c ────────────────────────────────────────────────────
include $(CLEAR_VARS)
LOCAL_MODULE           := ork_common
LOCAL_SRC_FILES        := src/common/log.c src/common/ipc.c
LOCAL_CFLAGS           := $(ORK_CFLAGS)
LOCAL_LDLIBS           := -llog -lpthread
include $(BUILD_STATIC_LIBRARY)

# ─── policy.c ────────────────────────────────────────────────────────
include $(CLEAR_VARS)
LOCAL_MODULE           := ork_policy
LOCAL_SRC_FILES        := src/policy/policy.c
LOCAL_CFLAGS           := $(ORK_CFLAGS)
LOCAL_STATIC_LIBRARIES := ork_common
include $(BUILD_STATIC_LIBRARY)

# ─── init_patch (statically linked - runs before /system is mounted) ─
include $(CLEAR_VARS)
LOCAL_MODULE           := init_patch
LOCAL_SRC_FILES        := src/init_patch/init_patch.c
LOCAL_CFLAGS           := $(ORK_CFLAGS)
LOCAL_STATIC_LIBRARIES := ork_common
LOCAL_FORCE_STATIC_EXECUTABLE := true
LOCAL_LDLIBS           := -llog
include $(BUILD_EXECUTABLE)

# ─── rootd ───────────────────────────────────────────────────────────
include $(CLEAR_VARS)
LOCAL_MODULE           := rootd
LOCAL_SRC_FILES        := src/rootd/rootd.c
LOCAL_CFLAGS           := $(ORK_CFLAGS)
LOCAL_STATIC_LIBRARIES := ork_common ork_policy
LOCAL_FORCE_STATIC_EXECUTABLE := true
LOCAL_LDLIBS           := -llog -lpthread
include $(BUILD_EXECUTABLE)

# ─── su ──────────────────────────────────────────────────────────────
include $(CLEAR_VARS)
LOCAL_MODULE           := su
LOCAL_SRC_FILES        := src/su/su.c
LOCAL_CFLAGS           := $(ORK_CFLAGS)
LOCAL_STATIC_LIBRARIES := ork_common
LOCAL_LDLIBS           := -llog
include $(BUILD_EXECUTABLE)

# ─── sudo ────────────────────────────────────────────────────────────
include $(CLEAR_VARS)
LOCAL_MODULE           := sudo
LOCAL_SRC_FILES        := src/sudo/sudo.c
LOCAL_CFLAGS           := $(ORK_CFLAGS)
LOCAL_STATIC_LIBRARIES := ork_common
LOCAL_LDLIBS           := -llog
include $(BUILD_EXECUTABLE)