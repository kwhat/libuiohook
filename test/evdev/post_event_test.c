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

#include <libevdev/libevdev-uinput.h>
#include <linux/input.h>
#include <stdlib.h>
#include <time.h>
#include <uiohook.h>

#include "input_helper.h"
#include "mouse_helper.h"
#include "evdev/mock_desktop.h"
#include "test_assert.h"

static int device_token;
static unsigned int create_calls, write_calls;
static struct input_event writes[48];
static time_t layout_time;

int clock_gettime(clockid_t clock, struct timespec *time) {
    TEST_ASSERT(clock == CLOCK_MONOTONIC);
    *time = (struct timespec) { .tv_sec = layout_time };
    return 0;
}

int libevdev_uinput_create_from_device(const struct libevdev *device, int fd,
        struct libevdev_uinput **uinput) {
    TEST_ASSERT(fd == LIBEVDEV_UINPUT_OPEN_MANAGED);
    TEST_ASSERT(libevdev_get_abs_minimum(device, ABS_X) == 0);
    TEST_ASSERT(libevdev_get_abs_minimum(device, ABS_Y) == 0);
    TEST_ASSERT(libevdev_get_abs_maximum(device, ABS_X) == UINT16_MAX);
    TEST_ASSERT(libevdev_get_abs_maximum(device, ABS_Y) == UINT16_MAX);
    create_calls++;
    *uinput = (struct libevdev_uinput *) &device_token;
    return 0;
}

void libevdev_uinput_destroy(struct libevdev_uinput *device) {
    TEST_ASSERT(device == (struct libevdev_uinput *) &device_token);
}

int libevdev_uinput_write_event(const struct libevdev_uinput *device,
        unsigned int type, unsigned int code, int value) {
    TEST_ASSERT(device == (struct libevdev_uinput *) &device_token);
    TEST_ASSERT(write_calls < sizeof(writes) / sizeof(writes[0]));
    writes[write_calls++] = (struct input_event) {
        .type = type, .code = code, .value = value
    };
    return 0;
}

static void post_key(uint16_t keycode, unsigned int native, event_type type) {
    uiohook_event event = { .type = type };
    event.data.keyboard.keycode = keycode;
    unsigned int first = write_calls;
    TEST_ASSERT(hook_post_event(&event) == UIOHOOK_SUCCESS);
    TEST_ASSERT(write_calls == first + 2);
    TEST_ASSERT(writes[first].type == EV_KEY && writes[first].code == native);
    TEST_ASSERT(writes[first].value == (type == EVENT_KEY_PRESSED ? 1 : 0));
    TEST_ASSERT(writes[first + 1].type == EV_SYN);
    TEST_ASSERT(writes[first + 1].code == SYN_REPORT && writes[first + 1].value == 0);
}

static void post_move(event_type type, int16_t x, int16_t y, int expected_x, int expected_y) {
    uiohook_event event = { .type = type };
    event.data.mouse.x = x;
    event.data.mouse.y = y;
    unsigned int first = write_calls;
    TEST_ASSERT(hook_post_event(&event) == UIOHOOK_SUCCESS);
    TEST_ASSERT(write_calls == first + 3);
    TEST_ASSERT(writes[first].type == EV_ABS && writes[first].code == ABS_X);
    TEST_ASSERT(writes[first].value == expected_x);
    TEST_ASSERT(writes[first + 1].type == EV_ABS && writes[first + 1].code == ABS_Y);
    TEST_ASSERT(writes[first + 1].value == expected_y);
    TEST_ASSERT(writes[first + 2].type == EV_SYN && writes[first + 2].code == SYN_REPORT);
}

static void test_absolute_posting(void) {
    static const screen_data extended[] = {
        { .number = 1, .x = 0, .y = 0, .width = 101, .height = 201 },
        { .number = 2, .x = -100, .y = -200, .width = 100, .height = 200 },
        { .number = 3, .x = -1000, .y = -1000, .width = 0, .height = 0 }
    };
    static const screen_data single[] = {
        { .number = 1, .x = 0, .y = 0, .width = 101, .height = 1 }
    };

    // Posting without monitor data retains the nonnegative coordinate fallback.
    post_move(EVENT_MOUSE_MOVED, 50, 80, 50, 80);

    layout_time++;
    mock_desktop.wayland_layout = extended;
    mock_desktop.wayland_layout_count = 3;
    int queries = mock_desktop.wayland_calls;
    post_move(EVENT_MOUSE_MOVED, -100, -200, 0, 0);
    post_move(EVENT_MOUSE_DRAGGED, -50, -100, 16384, 16384);
    post_move(EVENT_MOUSE_MOVED, 0, 0, 32768, 32768);
    post_move(EVENT_MOUSE_MOVED, 100, 200, UINT16_MAX, UINT16_MAX);
    post_move(EVENT_MOUSE_MOVED, -300, 400, 0, UINT16_MAX);
    TEST_ASSERT(mock_desktop.wayland_calls == queries + 1);

    // Reuse the same virtual device after a layout change, including a one-pixel axis.
    layout_time++;
    mock_desktop.wayland_layout = single;
    mock_desktop.wayland_layout_count = 1;
    post_move(EVENT_MOUSE_MOVED, 50, 5, 32768, 0);
    TEST_ASSERT(create_calls == 1);

    // A failed refresh retains the last usable layout.
    layout_time++;
    mock_desktop.wayland_layout = NULL;
    post_move(EVENT_MOUSE_MOVED, 50, 5, 32768, 0);

    // The Xinerama desktop goes from x = -1280 to x = 1919.
    layout_time++;
    unsetenv("WAYLAND_DISPLAY");
    mock_desktop.x11_available = true;
    mock_desktop.xinerama_available = true;
    post_move(EVENT_MOUSE_MOVED, -1280, 0, 0, 0);
    post_move(EVENT_MOUSE_MOVED, 1919, 1079, UINT16_MAX, UINT16_MAX);
}

int main(void) {
    mock_desktop_reset();
    setenv("WAYLAND_DISPLAY", "mock-wayland", 1);
    unload_input_helper();

    // No hook or explicit helper initialization precedes these crafted events.
    post_key(VC_UP, KEY_UP, EVENT_KEY_PRESSED);
    post_key(VC_UP, KEY_UP, EVENT_KEY_RELEASED);
    post_key(VC_DOWN, KEY_DOWN, EVENT_KEY_PRESSED);
    post_key(VC_DOWN, KEY_DOWN, EVENT_KEY_RELEASED);

    // Starting a hook after posting must preserve existing helper state.
    track_pointer_delta(10, -20);
    load_input_helper();
    int16_t x, y;
    get_pointer_position(&x, &y);
    TEST_ASSERT(x == 110 && y == 60);

    // A stopped hook frees its keymap; subsequent posting must initialize again.
    unload_input_helper();
    post_key(VC_A, KEY_A, EVENT_KEY_PRESSED);
    test_absolute_posting();
    TEST_ASSERT(create_calls == 1);
    unload_input_helper();
    unsetenv("WAYLAND_DISPLAY");
    return EXIT_SUCCESS;
}
