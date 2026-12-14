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

#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <uiohook.h>

#include "logger.h"
#include "mouse_helper.h"
#include "numeric_helper.h"
#include "wayland_helper.h"
#include "x11_helper.h"

// Motion after a button press suppresses the synthesized click on release.
static bool mouse_dragged = false;

bool is_mouse_dragged(void) {
    return mouse_dragged;
}

void set_mouse_dragged(bool dragged) {
    mouse_dragged = dragged;
}

// Self-tracked absolute pointer position.  evdev only reports relative deltas, so we
// accumulate them into an absolute position and clamp it to the display bounds.  The
// clamp doubles as a free re-anchor: the compositor pins the cursor at every screen edge,
// so clamping our tracked value to the same bounds re-syncs an axis whenever the pointer
// is driven into an edge.  Ground-truth seed / resync providers feed set_pointer_position.
static int tracked_x = 0, tracked_y = 0;

// Cached pointer bounding box (inclusive) derived from the monitor layout.
static bool bounds_valid = false;
static struct desktop_bounds pointer_bounds;

static int clamp_int(int value, int lo, int hi) {
    if (value < lo) { return lo; }
    if (value > hi) { return hi; }
    return value;
}

bool query_desktop_bounds(struct desktop_bounds *bounds) {
    unsigned char count = 0;
    screen_data *screens = hook_create_screen_info(&count);
    if (screens == NULL) {
        return false;
    }

    struct desktop_bounds layout = {
        .min_x = INT_MAX, .min_y = INT_MAX,
        .max_x = INT_MIN, .max_y = INT_MIN
    };
    for (unsigned char i = 0; i < count; i++) {
        screen_data screen = screens[i];
        if (screen.width == 0 || screen.height == 0) {
            continue;
        }

        int right = screen.x + screen.width - 1;
        int bottom = screen.y + screen.height - 1;
        if (screen.x < layout.min_x) {
            layout.min_x = screen.x;
        }
        if (screen.y < layout.min_y) {
            layout.min_y = screen.y;
        }
        if (right > layout.max_x) {
            layout.max_x = right;
        }
        if (bottom > layout.max_y) {
            layout.max_y = bottom;
        }
    }
    free(screens);

    if (layout.min_x > layout.max_x || layout.min_y > layout.max_y) {
        return false;
    }

    *bounds = layout;

    return true;
}

// Query the current absolute pointer position.  Used only to seed the self-tracker at
// startup; there is no per-event query.
int query_pointer_position(int16_t *x, int16_t *y) {
    // Favor the Wayland layer-shell probe: XWayland's XQueryPointer only knows the cursor
    // while it is over X surfaces, so it is unreliable under a Wayland session.
    if (getenv("WAYLAND_DISPLAY") != NULL) {
        if (wayland_query_pointer_position(x, y) == UIOHOOK_SUCCESS) {
            return UIOHOOK_SUCCESS;
        }

        logger(LOG_LEVEL_WARN, "%s [%u]: Wayland pointer probe failed, trying X11.\n",
                __FUNCTION__, __LINE__);
    }

    Display *display = x11_display();
    if (display == NULL) {
        logger(LOG_LEVEL_WARN, "%s [%u]: XDisplay is unavailable!\n",
                __FUNCTION__, __LINE__);
        return UIOHOOK_ERROR_X_OPEN_DISPLAY;
    }

    Window root, child;
    int root_x = 0, root_y = 0;
    int win_x = 0, win_y = 0;
    unsigned int mask = 0;

    // Query relative to the default root window; root_x/root_y come back in
    // root (global) coordinates regardless of which screen the pointer is on.
    if (!x11.XQueryPointer(display, DefaultRootWindow(display), &root, &child, &root_x, &root_y, &win_x, &win_y, &mask)) {
        logger(LOG_LEVEL_WARN, "%s [%u]: XQueryPointer failed!\n",
                __FUNCTION__, __LINE__);
        return UIOHOOK_FAILURE;
    }

    *x = (int16_t) root_x;
    *y = (int16_t) root_y;

    return UIOHOOK_SUCCESS;
}

// Initialize pointer tracking: compute bounds and seed from the X server, falling back
// to the top-left corner if the pointer position cannot be queried.
// TODO Replace the fallback with a uinput corner-slam so the real cursor matches on startup.
void init_pointer_tracking(void) {
    bounds_valid = query_desktop_bounds(&pointer_bounds);
    if (!bounds_valid) {
        logger(LOG_LEVEL_WARN, "%s [%u]: Unable to determine display bounds for pointer tracking!\n",
                __FUNCTION__, __LINE__);
    }

    int16_t seed_x, seed_y;
    if (query_pointer_position(&seed_x, &seed_y) == UIOHOOK_SUCCESS) {
        set_pointer_position(seed_x, seed_y);
    } else {
        tracked_x = pointer_bounds.min_x;
        tracked_y = pointer_bounds.min_y;
    }
}

// Apply a relative motion delta to the tracked absolute pointer position.
void track_pointer_delta(int dx, int dy) {
    tracked_x += dx;
    tracked_y += dy;

    if (bounds_valid) {
        tracked_x = clamp_int(tracked_x, pointer_bounds.min_x, pointer_bounds.max_x);
        tracked_y = clamp_int(tracked_y, pointer_bounds.min_y, pointer_bounds.max_y);
    }
}

// Anchor the tracked position to a known absolute coordinate (seed / ground-truth resync).
void set_pointer_position(int16_t x, int16_t y) {
    tracked_x = x;
    tracked_y = y;

    if (bounds_valid) {
        tracked_x = clamp_int(tracked_x, pointer_bounds.min_x, pointer_bounds.max_x);
        tracked_y = clamp_int(tracked_y, pointer_bounds.min_y, pointer_bounds.max_y);
    }
}

// Return the current tracked absolute pointer position.
void get_pointer_position(int16_t *x, int16_t *y) {
    *x = clamp_int16(tracked_x);
    *y = clamp_int16(tracked_y);
}
