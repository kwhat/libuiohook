/* libUIOHook: Cross-platform keyboard and mouse hooking from userland.
 * Copyright (C) 2006-2026 Alexander Barker.  All Rights Reserved.
 * https://github.com/kwhat/libuiohook/
 *
 * libUIOHook is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published
 * by the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * libUIOHook is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <libevdev/libevdev.h>
#include <libevdev/libevdev-uinput.h>
#include <linux/input.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <uiohook.h>

#include "input_helper.h"
#include "keycode_helper.h"
#include "logger.h"
#include "mouse_helper.h"
#include "wheel_helper.h"

// Dedicated virtual device used to inject synthetic events.  Created lazily on the first
// hook_post_event() call so hook-only users never spawn an unused virtual input device.
// Posting needs no X11: events are written straight to uinput.
static struct libevdev_uinput *post_uinput = NULL;

#define POST_AXIS_MAX UINT16_MAX

static pthread_mutex_t post_bounds_mutex = PTHREAD_MUTEX_INITIALIZER;
// Before the first successful layout query, preserve nonnegative coordinates.
static struct desktop_bounds post_bounds = { .max_x = POST_AXIS_MAX, .max_y = POST_AXIS_MAX };
static time_t post_bounds_checked = -1;


static struct desktop_bounds get_post_bounds(void) {
    struct timespec now;
    bool timed = clock_gettime(CLOCK_MONOTONIC, &now) == 0;

    pthread_mutex_lock(&post_bounds_mutex);
    struct desktop_bounds bounds = post_bounds;
    bool refresh = !timed || now.tv_sec > post_bounds_checked;
    if (refresh && timed) {
        post_bounds_checked = now.tv_sec;
    }
    pthread_mutex_unlock(&post_bounds_mutex);

    // Keep desktop round trips off the per-event path and allow posting to continue
    // with the last valid layout while a refresh is running or after a query fails.
    if (refresh && query_desktop_bounds(&bounds)) {
        pthread_mutex_lock(&post_bounds_mutex);
        if (!timed || now.tv_sec == post_bounds_checked) {
            post_bounds = bounds;
        } else {
            bounds = post_bounds;
        }
        pthread_mutex_unlock(&post_bounds_mutex);
    }

    return bounds;
}

static int normalize_post_coordinate(int coordinate, int minimum, int maximum) {
    if (coordinate <= minimum || minimum == maximum) {
        return 0;
    }

    if (coordinate >= maximum) {
        return POST_AXIS_MAX;
    }

    int span = maximum - minimum;

    return (int) (((int64_t) (coordinate - minimum) * POST_AXIS_MAX + span / 2) / span);
}

// Build the virtual device: keyboard keys and mouse buttons (EV_KEY), a scroll wheel
// (EV_REL) and an absolute pointer (EV_ABS) with fixed axes so a change in the monitor
// layout does not require recreating the device or losing pressed buttons and keys.
static int create_post_device(void) {
    struct libevdev *evdev = libevdev_new();
    if (evdev == NULL) {
        logger(LOG_LEVEL_ERROR, "%s [%u]: Failed to allocate evdev for the post device!\n",
                __FUNCTION__, __LINE__);
        return UIOHOOK_ERROR_OUT_OF_MEMORY;
    }

    libevdev_set_name(evdev, "libuiohook");

    // Keyboard keys and mouse buttons share the EV_KEY type.
    libevdev_enable_event_type(evdev, EV_KEY);
    for (unsigned int code = KEY_ESC; code < KEY_MAX; code++) {
        libevdev_enable_event_code(evdev, EV_KEY, code, NULL);
    }
    for (unsigned int code = BTN_LEFT; code <= BTN_TASK; code++) {
        libevdev_enable_event_code(evdev, EV_KEY, code, NULL);
    }

    // Scroll wheel.
    libevdev_enable_event_type(evdev, EV_REL);
    libevdev_enable_event_code(evdev, EV_REL, REL_WHEEL, NULL);
    libevdev_enable_event_code(evdev, EV_REL, REL_HWHEEL, NULL);

    struct input_absinfo axis = {
        .minimum = 0,
        .maximum = POST_AXIS_MAX
    };

    libevdev_enable_event_type(evdev, EV_ABS);
    libevdev_enable_event_code(evdev, EV_ABS, ABS_X, &axis);
    libevdev_enable_event_code(evdev, EV_ABS, ABS_Y, &axis);

    int err = libevdev_uinput_create_from_device(evdev, LIBEVDEV_UINPUT_OPEN_MANAGED, &post_uinput);

    // The uinput device does not retain the template, so it can be freed either way.
    libevdev_free(evdev);

    if (err != 0) {
        logger(LOG_LEVEL_ERROR, "%s [%u]: Failed to create post uinput device! (%d)\n",
                __FUNCTION__, __LINE__, err);
        post_uinput = NULL;
        return UIOHOOK_FAILURE;
    }

    return UIOHOOK_SUCCESS;
}

static int ensure_post_device(void) {
    if (post_uinput != NULL) {
        return UIOHOOK_SUCCESS;
    }

    return create_post_device();
}

static uint16_t uiocode_to_button(uint16_t button) {
    switch (button) {
        case MOUSE_BUTTON1:
            return BTN_LEFT;
        case MOUSE_BUTTON2:
            return BTN_RIGHT;
        case MOUSE_BUTTON3:
            return BTN_MIDDLE;
        case MOUSE_BUTTON4:
            return BTN_SIDE;
        case MOUSE_BUTTON5:
            return BTN_EXTRA;
    }

    return 0;
}

static int post_key_event(uiohook_event * const event) {
    // Prefer the rawcode carried on a captured event (the XKB key code) so round-tripping
    // needs no keymap lookup; fall back to the virtual-code mapping for crafted events.
    xkb_keycode_t keycode = event->data.keyboard.rawcode;
    if (keycode == 0) {
        keycode = uiocode_to_keycode(event->data.keyboard.keycode);
    }

    uint16_t code = keycode_to_event(keycode);
    if (code == 0) {
        logger(LOG_LEVEL_WARN, "%s [%u]: Unable to resolve scancode for keycode %u!\n",
                __FUNCTION__, __LINE__, event->data.keyboard.keycode);
        return UIOHOOK_FAILURE;
    }

    int value = (int) (event->type == EVENT_KEY_PRESSED);
    libevdev_uinput_write_event(post_uinput, EV_KEY, code, value);

    return UIOHOOK_SUCCESS;
}

static int post_mouse_button_event(uiohook_event * const event) {
    uint16_t code = uiocode_to_button(event->data.mouse.button);
    if (code == 0) {
        logger(LOG_LEVEL_WARN, "%s [%u]: Invalid button specified for mouse event! (%u)\n",
                __FUNCTION__, __LINE__, event->data.mouse.button);
        return UIOHOOK_FAILURE;
    }

    int value = event->type == EVENT_MOUSE_PRESSED ? 1 : 0;
    libevdev_uinput_write_event(post_uinput, EV_KEY, code, value);

    return UIOHOOK_SUCCESS;
}

static int post_mouse_wheel_event(uiohook_event * const event) {
    // Keep independent fractions for axes and native scroll modes.
    static double remainders[2][2];
    unsigned int axis = event->data.wheel.direction == WHEEL_HORIZONTAL_DIRECTION;
    unsigned int mode = event->data.wheel.type == WHEEL_BLOCK_SCROLL;

    double remainder = remainders[mode][axis];
    int32_t rotation;

    if (!wheel_post_rotation(&event->data.wheel, 1, &remainder, &rotation)) {
        return UIOHOOK_FAILURE;
    }

    if (rotation != 0) {
        unsigned int code = axis ? REL_HWHEEL : REL_WHEEL;
        if (libevdev_uinput_write_event(post_uinput, EV_REL, code, rotation) != 0) {
            return UIOHOOK_FAILURE;
        }
    }

    remainders[mode][axis] = remainder;

    return UIOHOOK_SUCCESS;
}

static int post_mouse_motion_event(uiohook_event * const event) {
    struct desktop_bounds bounds = get_post_bounds();
    int x = normalize_post_coordinate(event->data.mouse.x, bounds.min_x, bounds.max_x);
    int y = normalize_post_coordinate(event->data.mouse.y, bounds.min_y, bounds.max_y);
    if (libevdev_uinput_write_event(post_uinput, EV_ABS, ABS_X, x) != 0 ||
        libevdev_uinput_write_event(post_uinput, EV_ABS, ABS_Y, y) != 0
    ) {
        return UIOHOOK_FAILURE;
    }

    return UIOHOOK_SUCCESS;
}

UIOHOOK_API int hook_post_event(uiohook_event * const event) {
    if (ensure_post_device() != UIOHOOK_SUCCESS) {
        return UIOHOOK_FAILURE;
    }

    int status = UIOHOOK_FAILURE;
    switch (event->type) {
        case EVENT_KEY_PRESSED:
        case EVENT_KEY_RELEASED:
            status = post_key_event(event);
            break;

        case EVENT_MOUSE_PRESSED:
        case EVENT_MOUSE_RELEASED:
            status = post_mouse_button_event(event);
            break;

        case EVENT_MOUSE_WHEEL:
            status = post_mouse_wheel_event(event);
            break;

        case EVENT_MOUSE_MOVED:
        case EVENT_MOUSE_DRAGGED:
            status = post_mouse_motion_event(event);
            break;

        default:
            logger(LOG_LEVEL_WARN, "%s [%u]: Ignoring post event type %#X\n",
                    __FUNCTION__, __LINE__, event->type);
            status = UIOHOOK_FAILURE;
    }

    // Terminate the event frame so the kernel delivers it.
    if (status == UIOHOOK_SUCCESS) {
        if (libevdev_uinput_write_event(post_uinput, EV_SYN, SYN_REPORT, 0) != 0) {
            status = UIOHOOK_FAILURE;
        }
    }

    return status;
}

// Destroy the lazily created post device at library unload.
__attribute__ ((destructor))
static void unload_post_event(void) {
    if (post_uinput != NULL) {
        libevdev_uinput_destroy(post_uinput);
        post_uinput = NULL;
    }
}
