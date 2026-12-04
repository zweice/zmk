/*
 * Keep-awake behavior.
 *
 *   &keep_awake KA_TOG    start / stop (runs until switched off, no time limit)
 *
 * While active, taps an otherwise unused key (F24 by default) so the host's
 * idle timer resets and Windows neither locks the screen nor goes to sleep.
 *
 * The tap never mixes with real typing:
 *  - Idle gate: it is only sent after `idle-ms` (15 s) without any physical
 *    key press or release, then at most every `interval-ms` (15 s). While you
 *    type, real key strokes keep the PC awake anyway, so no tap is needed.
 *  - Clean report: it is skipped while any key or modifier is held, or while
 *    the firmware itself is typing (status line, clock, macros); the idle
 *    window then simply starts over.
 *  - Atomic: press and release are sent back to back inside one work item.
 *    Physical key events are processed on the same (single-threaded) system
 *    work queue, so none can be handled in between - F24 can never share a
 *    report with another key, and no real key is ever delayed.
 *
 * The tap is injected straight into the HID report instead of raising a
 * keycode event, so caps-word, combos and the activity/sleep logic never see
 * it. Deep sleep (2 h without a real key press, battery only) is blocked
 * while keep-awake runs.
 *
 * Indicator: the blue (BT) LED stays lit while active.
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT zmk_behavior_keep_awake

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <drivers/behavior.h>

#include <zmk/activity.h>
#include <zmk/behavior.h>
#include <zmk/endpoints.h>
#include <zmk/hid.h>
#include <dt-bindings/zmk/hid_usage_pages.h>
#include <dt-bindings/zmk/keep_awake.h>
#include <zmk/keep_awake.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define KA_KEY DT_INST_PROP(0, keycode)
#define KA_INTERVAL_MS DT_INST_PROP(0, interval_ms)
#define KA_IDLE_MS DT_INST_PROP(0, idle_ms)

static bool active;
static int64_t last_tap_at;
static uint32_t taps; /* since keep-awake was switched on */

bool zmk_behavior_queue_busy(void);

/* implemented in leds.c (blue/BT LED used as indicator) */
void led_keep_awake_set(bool on);
void led_keep_awake_refresh(void);

static void keep_awake_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(keep_awake_work, keep_awake_work_handler);

/* ---- read-only state for the status-info behavior (include/zmk/keep_awake.h) ---- */
bool zmk_keep_awake_is_active(void) { return active; }

uint32_t zmk_keep_awake_taps(void) { return taps; }

/* nothing held: no key, no modifier (physically or by the firmware) */
static bool keyboard_report_empty(void) {
    const struct zmk_hid_keyboard_report *r = zmk_hid_get_keyboard_report();
    if (r->body.modifiers) {
        return false;
    }
    for (size_t i = 0; i < sizeof(r->body.keys); i++) {
        if (r->body.keys[i]) {
            return false;
        }
    }
#if CONFIG_ADAPATIVE_NKRO
    /* keys beyond the 6-key report live in a separate NKRO bitmap */
    extern struct zmk_adapative_nkro adapative_nkro;
    for (size_t i = 0; i < sizeof(adapative_nkro.nkro_report.body.keys); i++) {
        if (adapative_nkro.nkro_report.body.keys[i]) {
            return false;
        }
    }
#endif
    return true;
}

/* press + release back to back; see the header comment for why this is atomic */
static void tap(void) {
    zmk_hid_keyboard_press(KA_KEY);
    zmk_endpoints_send_report(HID_USAGE_KEY);
    zmk_hid_keyboard_release(KA_KEY);
    zmk_endpoints_send_report(HID_USAGE_KEY);
    taps++;
}

static void stop(void) {
    active = false;
    k_work_cancel_delayable(&keep_awake_work);
    led_keep_awake_set(false);
    zmk_activity_inhibit_sleep(false);
    LOG_INF("keep-awake off");
}

static void keep_awake_work_handler(struct k_work *work) {
    if (!active) {
        return;
    }

    int64_t now = k_uptime_get();
    int64_t idle = now - zmk_activity_last_key_ms();
    int64_t since_tap = now - last_tap_at;
    int64_t wait;
    if (idle < KA_IDLE_MS) {
        wait = KA_IDLE_MS - idle; /* still typing: real keys keep the PC awake */
    } else if (since_tap < KA_INTERVAL_MS) {
        wait = KA_INTERVAL_MS - since_tap;
    } else if (!keyboard_report_empty() || zmk_behavior_queue_busy()) {
        /* a key held for > idle-ms (or firmware still typing): start the window over.
         * Releasing the key is a key event, which resets the idle gate anyway. */
        wait = KA_IDLE_MS;
    } else {
        tap();
        last_tap_at = now;
        wait = KA_INTERVAL_MS;
    }

    led_keep_awake_refresh();
    k_work_schedule(&keep_awake_work, K_MSEC(MAX(wait, 50)));
}

static void toggle(void) {
    if (active) {
        stop();
        return;
    }
    active = true;
    last_tap_at = k_uptime_get() - KA_INTERVAL_MS; /* only the idle gate counts for the first tap */
    taps = 0;
    LOG_INF("keep-awake on");
    led_keep_awake_set(true);
    zmk_activity_inhibit_sleep(true);
    k_work_schedule(&keep_awake_work, K_NO_WAIT);
}

static int behavior_keep_awake_init(const struct device *dev) { return 0; }

static int on_keymap_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
    switch (binding->param1) {
    case KA_TOG:
        toggle();
        break;
    default:
        LOG_ERR("keep-awake: unknown command %d", binding->param1);
        return -ENOTSUP;
    }
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_keymap_binding_released(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_keep_awake_driver_api = {
    .binding_pressed = on_keymap_binding_pressed,
    .binding_released = on_keymap_binding_released,
};

DEVICE_DT_INST_DEFINE(0, behavior_keep_awake_init, NULL, NULL, NULL, APPLICATION,
                      CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &behavior_keep_awake_driver_api);

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
