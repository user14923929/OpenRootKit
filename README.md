# OpenRootKit

> Open-source systemless root solution for Android with both `su` and `sudo` support.

## [**KEEP ANDROID OPEN**](https://keepandroidopen.org/)

[![Build](https://github.com/user14923929/OpenRootKit/actions/workflows/build.yml/badge.svg)](https://github.com/user14923929/OpenRootKit/actions)
[![License: GPL-2.0](https://img.shields.io/badge/License-GPL--2.0-blue.svg)](LICENSE)
![Platform: Android](https://img.shields.io/badge/platform-Android%208%2B-green)
![Language: C](https://img.shields.io/badge/language-C11-lightgrey)

---

## What is OpenRootKit?

OpenRootKit is a fully open-source, systemless root framework for Android. It is inspired by Magisk but designed around transparency, auditability, and a proper Unix privilege model — including both `su` (interactive root shell) and `sudo` (per-command elevation with a policy file).

**Key differences from Magisk:**

| Feature | Magisk | OpenRootKit |
|---|---|---|
| License | Custom | GPL-2.0 |
| `su` support | ✅ | ✅ |
| `sudo` support | ❌ | ✅ |
| Policy format | Binary DB | Human-readable JSON |
| Per-command ACL | ❌ | ✅ |
| Codebase language | C++ | C (C11) |
| Companion app | Required | Optional |

---

## Architecture

```
Bootloader
  └─> Kernel
        └─> initramfs: /init  (init_patch shim)
              ├─ launches rootd early
              └─ exec /init.orig  (original Android init)

rootd  (root daemon, PID ~2)
  ├─ Unix socket: /dev/.ork/rootd.sock
  ├─ Policy engine: /data/adb/ork/policy.json
  └─ Module overlayfs mounts

su  ──IPC──> rootd ──policy_check_su()──> allow/deny/prompt
sudo ──IPC──> rootd ──policy_check_sudo()──> allow/deny/prompt
```

### Components

| Binary | Location | Purpose |
|---|---|---|
| `init_patch` | `/init` (shim) | Launches rootd before Android init |
| `rootd` | `/sbin/rootd` | Root daemon, IPC server, policy engine |
| `su` | `/system/xbin/su` | Interactive root shell / uid switch |
| `sudo` | `/system/xbin/sudo` | Single-command elevation with ACL |

---

## Policy file

OpenRootKit uses a JSON policy file at `/data/adb/ork/policy.json`.

```json
{
  "version": 1,
  "entries": [
    {
      "package":     "com.example.termux",
      "uid":         10123,
      "su_policy":   "allow",
      "sudo_policy": "allow",
      "sudo_cmds":   [],
      "notify":      true,
      "log":         true
    },
    {
      "package":     "com.example.myapp",
      "uid":         10200,
      "su_policy":   "deny",
      "sudo_policy": "allow",
      "sudo_cmds":   ["dumpsys", "/system/bin/pm list packages"],
      "notify":      true,
      "log":         true
    }
  ]
}
```

### Policy decisions

| Value | Meaning |
|---|---|
| `"allow"` | Always grant without prompting |
| `"deny"` | Always deny |
| `"prompt"` | Ask the user via companion app notification |

### `sudo_cmds`

When `sudo_policy` is `"allow"` and `sudo_cmds` is a non-empty list, only the listed commands (or commands starting with a listed prefix) are permitted. An empty list means all commands are allowed.

---

## Building

### Prerequisites

- [Android NDK r26+](https://developer.android.com/ndk/downloads)
- CMake 3.22+

### Build for arm64

```bash
cmake \
  -DCMAKE_TOOLCHAIN_FILE=$NDK_HOME/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-26 \
  -DCMAKE_BUILD_TYPE=Release \
  -B build/arm64

cmake --build build/arm64 --parallel
```

Binaries will be in `build/arm64/`: `init_patch`, `rootd`, `su`, `sudo`.

### Debug build

```bash
cmake ... -DORK_DEBUG=ON -DCMAKE_BUILD_TYPE=Debug -B build/debug
```

---

## Installation

```bash
# Push binaries (device connected via adb with root)
./scripts/install.sh --boot /path/to/boot.img --arch arm64
```

The installer will:

1. Push `rootd`, `su`, `sudo` to `/data/adb/ork/`
2. Unpack the boot image, rename `/init` → `/init.orig`
3. Inject `init_patch` as the new `/init`
4. Repack the boot image as `boot_patched.img`

Flash the patched image manually:

```bash
fastboot flash boot boot_patched.img
```

---

## Usage

### `su`

```bash
# Open a root shell
su

# Run a command as root
su -c "id"

# Switch to a specific uid
su 1000

# Login shell (sets HOME, USER, PATH)
su -l
```

### `sudo`

```bash
# Run a single command as root
sudo dumpsys battery

# Run as a specific user
sudo -u shell am start ...

# Non-interactive mode (fail instead of prompting)
sudo -n reboot recovery
```

---

## Module system

Modules are ZIP archives placed in `/data/adb/ork/modules/`. Each module can overlay files onto `/system`, `/vendor`, etc. without modifying the actual partitions (systemless via overlayfs).

Module structure:

```
my-module.zip
├── module.prop       # id, name, version, description
├── customize.sh      # installer script (optional)
└── system/           # overlaid on /system at boot
    └── bin/
        └── mytool
```

See `module-template/` for a starter template.

---

## Security model

- `rootd` runs as uid 0 and is the **only** process that can grant elevated privileges.
- `su` and `sudo` communicate with `rootd` over a Unix socket (`/dev/.ork/rootd.sock`) owned by root with mode `0600`.
- Caller identity is verified using `SO_PEERCRED` — it is not possible for a non-root process to spoof its uid.
- Policy decisions are logged to `/data/adb/ork/ork.log` when `"log": true`.

---

## Project structure

```
OpenRootKit/
├── include/
│   ├── ork.h           # Shared types, IPC protocol, constants
│   ├── ipc.h           # IPC helper declarations
│   └── policy.h        # Policy engine API
├── src/
│   ├── common/
│   │   ├── log.c       # Logging (logcat + file)
│   │   └── ipc.c       # Unix socket helpers
│   ├── init_patch/
│   │   └── init_patch.c  # Init shim
│   ├── rootd/
│   │   └── rootd.c     # Root daemon
│   ├── su/
│   │   └── su.c        # su binary
│   ├── sudo/
│   │   └── sudo.c      # sudo binary
│   └── policy/
│       └── policy.c    # JSON policy engine
├── scripts/
│   └── install.sh      # Installer / initramfs patcher
├── module-template/    # Starter template for modules
├── Android.mk          # AOSP build system
├── CMakeLists.txt      # CMake / NDK build
└── .github/
    └── workflows/
        └── build.yml   # CI: builds all ABIs on push
```

---

## Roadmap

- [ ] Companion Android app (policy UI, prompt notifications)
- [ ] Module manager UI
- [ ] `sudo -l` (list allowed commands)
- [ ] User prompt with timeout in rootd
- [ ] Zygisk-compatible module API
- [ ] MagiskHide / DenyList equivalent
- [ ] A/B slot support in installer

---

## Contributing

Pull requests are welcome. Please open an issue first for large changes.

Code style: C11, `clang-format` with the provided `.clang-format`, no C++ features, no external dependencies beyond the Android NDK.

---

## License

GPL-2.0-only — see [LICENSE](LICENSE).

OpenRootKit is not affiliated with, endorsed by, or derived from Magisk.
