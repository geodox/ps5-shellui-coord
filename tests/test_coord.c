#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

static uint64_t g_fake_now = 10000;
static int g_kill_count = 0;
static pid_t g_last_killed = 0;
static int g_toast_count = 0;
static char g_last_toast[256];

static uint64_t fake_now_ms(void) { return g_fake_now; }
static int fake_kill(pid_t pid) { g_kill_count++; g_last_killed = pid; return 0; }
static void fake_notify(const char *msg) {
    g_toast_count++;
    snprintf(g_last_toast, sizeof(g_last_toast), "%s", msg);
}

#define SHELLUI_COORD_DIR "/tmp/test-shellui-coord"
#define SHELLUI_COORD_NOW_MS() fake_now_ms()
#define SHELLUI_COORD_KILL_FN(pid) fake_kill(pid)

#include "../include/shellui_coord.h"

static void reset_env(void) {
    unlink(SHELLUI_COORD_DIR "/state.bin");
    unlink(SHELLUI_COORD_DIR "/state.lock");
    unlink(SHELLUI_COORD_DIR "/attach.lock");
    g_fake_now = 10000;
    g_kill_count = 0;
    g_last_killed = 0;
    g_toast_count = 0;
    g_last_toast[0] = '\0';
}

static void test_coalesce_and_toast(void) {
    reset_env();
    /* Payload A requests at t=10000 (default 3500ms -> deadline 13500) */
    assert(shellui_coord_request("wh_bridge", 59, 0, 0) == 0);
    assert(shellui_coord_tick(59, fake_notify) == 0);

    /* Payload B requests at t=11500 -> slides deadline to 15000, coalesces names */
    g_fake_now = 11500;
    assert(shellui_coord_request("ps5-discord-ng", 59, 0, 0) == 0);
    /* Duplicate requester name should be deduplicated */
    assert(shellui_coord_request("wh_bridge", 59, 0, 0) == 0);

    /* At t=13999 (1001ms before 15000): no toast yet */
    g_fake_now = 13999;
    assert(shellui_coord_tick(59, fake_notify) == 0);
    assert(g_toast_count == 0);

    /* At t=14000 (1000ms before 15000): toast fires once */
    g_fake_now = 14000;
    assert(shellui_coord_tick(59, fake_notify) == 1);
    assert(g_toast_count == 1);
    assert(strcmp(g_last_toast, "Reloading PS5 UI (wh_bridge, ps5-discord-ng)...") == 0);
    assert(g_kill_count == 0);

    /* At t=14500: still waiting, no second toast */
    g_fake_now = 14500;
    assert(shellui_coord_tick(59, fake_notify) == 0);
    assert(g_toast_count == 1);
    assert(g_kill_count == 0);

    /* Hold attach.lock -> tick at deadline must defer instead of killing mid-patch */
    int afd = shellui_coord_attach_lock(100);
    assert(afd >= 0);
    g_fake_now = 15000;
    assert(shellui_coord_tick(59, fake_notify) == 0);
    assert(g_kill_count == 0);
    shellui_coord_attach_unlock(afd);

    /* Now attach.lock is free -> kill executes once */
    assert(shellui_coord_tick(59, fake_notify) == 2);
    assert(g_kill_count == 1);
    assert(g_last_killed == 59);

    /* Subsequent tick is idle */
    assert(shellui_coord_tick(59, fake_notify) == 0);
    assert(g_kill_count == 1);

    /* Peer payloads check intentional kill */
    assert(shellui_coord_was_intentional(59) == 1);
    assert(shellui_coord_was_intentional(60) == 0);
    g_fake_now += 20000;
    assert(shellui_coord_was_intentional(59) == 0);
    printf("PASS: test_coalesce_and_toast\n");
}

static void test_max_wait_cap(void) {
    reset_env();
    /* First request at t=10000, debounce 3500, max_wait 6000 -> hard cap 16000 */
    assert(shellui_coord_request("p1", 70, 3500, 6000) == 0);
    g_fake_now = 12000;
    assert(shellui_coord_request("p2", 70, 3500, 6000) == 0); /* 15500 */
    g_fake_now = 14000;
    assert(shellui_coord_request("p3", 70, 3500, 6000) == 0); /* capped at 16000 */

    g_fake_now = 15000;
    assert(shellui_coord_tick(70, fake_notify) == 1);
    assert(strcmp(g_last_toast, "Reloading PS5 UI (p1, p2, p3)...") == 0);

    g_fake_now = 16000;
    assert(shellui_coord_tick(70, fake_notify) == 2);
    assert(g_kill_count == 1);
    printf("PASS: test_max_wait_cap\n");
}

static void test_immediate_and_stale_pid(void) {
    reset_env();
    assert(shellui_coord_request("manual", 80, SHELLUI_COORD_IMMEDIATE, SHELLUI_COORD_IMMEDIATE) == 0);
    /* Toast fires immediately at t=10000 (deadline=11000) */
    assert(shellui_coord_tick(80, fake_notify) == 1);
    assert(g_toast_count == 1);
    /* If SceShellUI already respawned as pid 81 before deadline, cancel instead of killing 81 */
    g_fake_now = 11000;
    assert(shellui_coord_tick(81, fake_notify) == 0);
    assert(g_kill_count == 0);
    printf("PASS: test_immediate_and_stale_pid\n");
}

static void test_reboot_reset(void) {
    reset_env();
    g_fake_now = 500000;
    assert(shellui_coord_request("p1", 59, 3500, 10000) == 0);
    /* Simulate reboot: CLOCK_MONOTONIC resets to 2000 < 500000 */
    g_fake_now = 2000;
    assert(shellui_coord_tick(59, fake_notify) == 0);
    assert(g_toast_count == 0);
    assert(g_kill_count == 0);
    printf("PASS: test_reboot_reset\n");
}

int main(void) {
    test_coalesce_and_toast();
    test_max_wait_cap();
    test_immediate_and_stale_pid();
    test_reboot_reset();
    printf("ALL TESTS PASSED\n");
    return 0;
}
