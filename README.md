# ps5-shellui-coord

Header-only C99/C11 cooperative `SceShellUI` restart & `PT_ATTACH` coordinator for PS5 payloads.

When multiple payloads hook `SceShellUI` (e.g. `ps5-discord-ng`, `ps5-wh-widgets`, etc.), launching them together via an autoloader normally causes multiple back-to-back `SceShellUI` reloads, `PT_ATTACH` races, and false crash-loop detections.

`shellui_coord.h` solves this with **zero extra daemon**:
- **Coalesced restarts:** Multiple restart requests within a configurable sliding debounce window (default **3.5 s**, capped at **10 s**) merge into **one** `SceShellUI` reload.
- **Single toast warning:** Fires one PS5 notification (`"Reloading PS5 UI (payloadA, payloadB)..."`) **1 second** before killing `SceShellUI`.
- **Intentional-kill tracking:** Every cooperating payload can check `shellui_coord_was_intentional(old_pid)` so peer restarts never trip crash-loop guards.
- **Serialized `PT_ATTACH`:** `shellui_coord_attach_lock()` / `shellui_coord_attach_unlock()` uses kernel-managed `flock()` so payloads hook in deterministic serial order and `SceShellUI` is never killed mid-patch.
- **Reboot-safe:** Automatically discards stale state when `CLOCK_MONOTONIC` resets after a reboot.

## Usage

Copy `include/shellui_coord.h` into your project (or add this repo as a git submodule) and include it:

```c
#include "shellui_coord.h"

/* 1. Wrap PT_ATTACH -> patch -> PT_DETACH */
int afd = shellui_coord_attach_lock(5000);
if (afd >= 0) {
    install_my_shellui_hooks(shell_pid);
    shellui_coord_attach_unlock(afd);
}

/* 2. Request a coalesced restart after a fresh install (0 = defaults: 3.5s / 10s) */
shellui_coord_request("my-payload", shell_pid, 0, 0);

/* 3. In your watcher loop (~100-250 ms), drive pending restarts */
shellui_coord_tick(current_shell_pid, my_notify_fn);

/* 4. When SceShellUI PID changes, check whether a peer killed it intentionally */
if (!shellui_coord_was_intentional(old_shell_pid)) {
    /* unexpected crash handling */
}
```

For a manual "Reload PS5 UI" button, pass `SHELLUI_COORD_IMMEDIATE` for `debounce_ms` and `max_wait_ms` to show the 1 s toast immediately and reload 1 s later.

## Configuration Macros

Define any of these before `#include "shellui_coord.h"` to override defaults:

| Macro | Default | Description |
| --- | --- | --- |
| `SHELLUI_COORD_DIR` | `"/data/shellui-coord"` | Shared lock & state directory |
| `SHELLUI_COORD_DEFAULT_DEBOUNCE_MS` | `3500u` | Sliding debounce window |
| `SHELLUI_COORD_DEFAULT_MAX_WAIT_MS` | `10000u` | Hard max wait from first request in batch |
| `SHELLUI_COORD_TOAST_LEAD_MS` | `1000u` | Warning toast lead time before `SIGKILL` |
| `SHELLUI_COORD_INTENTIONAL_WINDOW_MS` | `15000u` | Window for `shellui_coord_was_intentional()` |

## Host Unit Tests

```bash
cc -Wall -Wextra -Werror -O2 tests/test_coord.c -o /tmp/test_coord && /tmp/test_coord
```

## License

MIT — see [LICENSE](LICENSE).
