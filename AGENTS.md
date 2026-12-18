# Agent Integration Guide — `ps5-shellui-coord`

Use this guide when integrating `include/shellui_coord.h` into any PS5 payload that attaches to or hooks `SceShellUI` (Hermes/RNPS, Mono/C#, native vtables, etc.).

## Core Rules (Do Not Break)

1. **Never call `kill(shell_pid, SIGKILL)` directly** in a cooperating payload. Always route both fresh-install auto-reloads and manual "Reload PS5 UI" triggers through `shellui_coord_request()` + `shellui_coord_tick()`.
2. **Never override `SHELLUI_COORD_DIR`** (`"/data/shellui-coord"`) in production payloads — all payloads must share the exact same directory to coalesce restarts and share `attach.lock`.
3. **Never change `struct shellui_coord_state` layout or `SHELLUI_COORD_MAGIC`** without bumping `SHELLUI_COORD_VERSION` and updating every consuming payload.
4. **Never hold `shellui_coord_attach_lock()` while calling `shellui_coord_tick()`** — `tick()` checks `attach.lock` non-blockingly (`LOCK_NB`) before killing `SceShellUI`, so holding it would defer the kill forever.

---

## 5-Step Payload Integration Checklist

### 1. Vendor or submodule the header
Copy `include/shellui_coord.h` into the target payload (e.g. `src/shellui_coord.h`) or add this repo as a git submodule, then:

```c
#include "shellui_coord.h"
```

Keep a 1-line toast callback matching `void (*)(const char *msg)` (using your payload's existing `sceKernelSendNotificationRequest` / notify helper):

```c
static void coord_notify_cb(const char *msg) {
    my_notify("%s", msg);
}
```

### 2. Serialize `PT_ATTACH` with `attach.lock`
Wrap your `SceShellUI` attach/patch/detach function so `attach.lock` is **always** unlocked on every return path (use a thin wrapper around an `*_unlocked` helper):

```c
static int install_shellui(pid_t shell_pid, ...) {
    int afd = shellui_coord_attach_lock(5000);
    int rc  = install_shellui_unlocked(shell_pid, ...);
    shellui_coord_attach_unlock(afd);
    return rc;
}
```

Keep your existing `PT_ATTACH` retry loop inside `install_shellui_unlocked()` as a fallback for any non-cooperating third-party payload.

### 3. Request a coalesced restart on fresh install (and manual reload)
- **Fresh hook install** (only when hooks were newly installed, *not* on re-attach to an already-hooked `SceShellUI`):
  ```c
  if (was_fresh_install && shell_pid > 0) {
      shellui_coord_request("my-payload", shell_pid, 0, 0); /* default: 3.5s sliding / 10s max */
  }
  ```
  - Use a short, readable `requester` name (e.g. `"ps5-discord-ng"`, `"wh_bridge"`) — it appears in the single PS5 toast (`"Reloading PS5 UI (wh_bridge, ps5-discord-ng)..."`).
  - No need to skip auto-restart when a game is running (restarting `SceShellUI` does not interrupt running games).
- **Manual "Reload PS5 UI" button (web UI / RPC):**
  ```c
  shellui_coord_request("my-payload", current_shell_pid,
                        SHELLUI_COORD_IMMEDIATE, SHELLUI_COORD_IMMEDIATE);
  ```
  This triggers the 1-second warning toast immediately and kills `SceShellUI` 1 second later.

### 4. Drive `shellui_coord_tick()` in your watcher loop
Call `shellui_coord_tick()` every **100–250 ms** from your resident loop:

```c
int trc = shellui_coord_tick(shell_pid, coord_notify_cb);
if (trc == 1) log("Sent 1s warning toast for coalesced SceShellUI restart");
if (trc == 2) log("Executed coalesced SceShellUI restart");
```

- **One-shot payloads (no resident loop):** `shellui_coord_request()` still works if any other resident cooperating payload is running. If your one-shot payload might run alone, loop `shellui_coord_tick(cur_pid, coord_notify_cb)` every 100 ms until it returns `2` or `find_pid("SceShellUI") != target_pid`.

### 5. Recognize peer intentional restarts on respawn
When your watcher detects `SceShellUI` changed PID (`new_pid > 0 && new_pid != old_shell_pid`):

```c
int intentional = shellui_coord_was_intentional(old_shell_pid);
```

- If `intentional == 1`, **do not** increment your crash-loop burst counter.
- Poll fast (`100 ms` up to `30 s`) for required modules (`libhermes`, `libmonosgen`, etc.), settle briefly (`~200 ms`), then call your `attach.lock`-wrapped `install_shellui(new_pid, ...)` so hooks chain cleanly before early RN bundles evaluate.

---

## Verifying Changes to `shellui_coord.h`

Run the host unit tests (WSL / Linux) with warnings as errors before committing:

```bash
cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -O2 tests/test_coord.c -o /tmp/test_coord && /tmp/test_coord
```
