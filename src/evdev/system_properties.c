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

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <uiohook.h>
#include <X11/Xlib.h>
#include <X11/XKBlib.h>

#include "input_helper.h"
#include "logger.h"
#include "numeric_helper.h"
#include "wayland_helper.h"
#include "x11_helper.h"

UIOHOOK_API screen_data* hook_create_screen_info(unsigned char *count) {
    *count = 0;
    screen_data *screens = NULL;

    // Favor Wayland: XOpenDisplay() succeeds under XWayland but reports XWayland's view,
    // so whenever a Wayland session is present use the native xdg-output layout first.
    if (getenv("WAYLAND_DISPLAY") != NULL) {
        screen_data *wl_screens = wayland_create_screen_info(count);
        if (wl_screens != NULL) {
            return wl_screens;
        }

        logger(LOG_LEVEL_WARN, "%s [%u]: Wayland screen info unavailable, trying X11.\n",
                __FUNCTION__, __LINE__);
    }

    Display *display = x11_display();
    if (display == NULL) {
        logger(LOG_LEVEL_WARN, "%s [%u]: X11 display is unavailable!\n",
                __FUNCTION__, __LINE__);
        return NULL;
    }

    // Prefer the multi-monitor layout from Xinerama; query it fresh so a monitor
    // hotplug is always reflected without a cached-resource watcher.
    if (x11_has(X11_CAP_XINERAMA) && x11.XineramaIsActive(display)) {
        int xine_count = 0;
        XineramaScreenInfo *xine_info = x11.XineramaQueryScreens(display, &xine_count);

        if (xine_info != NULL) {
            if (xine_count > UINT8_MAX) {
                *count = UINT8_MAX;

                logger(LOG_LEVEL_WARN, "%s [%u]: Screen count overflow detected!\n",
                        __FUNCTION__, __LINE__);
            } else {
                *count = (uint8_t) xine_count;
            }

            screens = malloc(sizeof(screen_data) * xine_count);

            if (screens != NULL) {
                for (int i = 0; i < xine_count; i++) {
                    screens[i] = (screen_data) {
                        .number = xine_info[i].screen_number,
                        .x = clamp_int16(xine_info[i].x_org),
                        .y = clamp_int16(xine_info[i].y_org),
                        .width = clamp_uint16(xine_info[i].width),
                        .height = clamp_uint16(xine_info[i].height)
                    };
                }
            }

            x11.XFree(xine_info);
        }
    } else {
        // Single-screen fallback from the default screen geometry.
        Screen *default_screen = DefaultScreenOfDisplay(display);

        if (default_screen->width > 0 && default_screen->height > 0) {
            screens = malloc(sizeof(screen_data));

            if (screens != NULL) {
                *count = 1;
                screens[0] = (screen_data) {
                    .number = 1,
                    .x = 0,
                    .y = 0,
                    .width = clamp_uint16(default_screen->width),
                    .height = clamp_uint16(default_screen->height)
                };
            }
        }
    }

    return screens;
}

UIOHOOK_API long int hook_get_auto_repeat_rate(void) {
    bool successful = false;
    long int value = -1;
    unsigned int delay = 0, rate = 0;

    // Favor the compositor's wl_keyboard repeat_info under Wayland.
    if (getenv("WAYLAND_DISPLAY") != NULL) {
        int32_t wl_rate = -1, wl_delay = -1;
        if (wayland_get_repeat_info(&wl_rate, &wl_delay) == UIOHOOK_SUCCESS && wl_rate > 0) {
            // Wayland reports repeats per second; return the inter-repeat interval in ms
            // to match the value the XKB path historically returned.
            return (long int) (1000 / wl_rate);
        }
    }

    // Check and make sure we could connect to the x server.
    Display *display = x11_display();
    if (display != NULL) {
        // Attempt to acquire the keyboard auto repeat rate using the XKB extension.
        if (!successful) {
            successful = x11.XkbGetAutoRepeatRate(display, XkbUseCoreKbd, &delay, &rate);

            if (successful) {
                logger(LOG_LEVEL_DEBUG, "%s [%u]: XkbGetAutoRepeatRate: %u.\n",
                        __FUNCTION__, __LINE__, rate);
            }
        }
    } else {
        logger(LOG_LEVEL_WARN, "%s [%u]: XDisplay display is unavailable!\n",
                __FUNCTION__, __LINE__);
    }

    if (successful) {
        value = (long int) rate;
    }

    return value;
}

UIOHOOK_API long int hook_get_auto_repeat_delay(void) {
    bool successful = false;
    long int value = -1;
    unsigned int delay = 0, rate = 0;

    // Favor the compositor's wl_keyboard repeat_info under Wayland.  The delay is in ms
    // on both, so it is returned directly.
    if (getenv("WAYLAND_DISPLAY") != NULL) {
        int32_t wl_rate = -1, wl_delay = -1;
        if (wayland_get_repeat_info(&wl_rate, &wl_delay) == UIOHOOK_SUCCESS && wl_delay >= 0) {
            return (long int) wl_delay;
        }
    }

    // Check and make sure we could connect to the x server.
    Display *display = x11_display();
    if (display != NULL) {
        // Attempt to acquire the keyboard auto repeat rate using the XKB extension.
        if (!successful) {
            successful = x11.XkbGetAutoRepeatRate(display, XkbUseCoreKbd, &delay, &rate);

            if (successful) {
                logger(LOG_LEVEL_DEBUG, "%s [%u]: XkbGetAutoRepeatRate: %u.\n",
                        __FUNCTION__, __LINE__, delay);
            }
        }
    } else {
        logger(LOG_LEVEL_WARN, "%s [%u]: XDisplay display is unavailable!\n",
                __FUNCTION__, __LINE__);
    }

    if (successful) {
        value = (long int) delay;
    }

    return value;
}

UIOHOOK_API long int hook_get_pointer_acceleration_multiplier(void) {
    long int value = -1;
    int accel_numerator, accel_denominator, threshold;

    // Check and make sure we could connect to the x server.
    Display *display = x11_display();
    if (display != NULL) {
        x11.XGetPointerControl(display, &accel_numerator, &accel_denominator, &threshold);
        if (accel_denominator >= 0) {
            logger(LOG_LEVEL_DEBUG, "%s [%u]: XGetPointerControl: %i.\n",
                    __FUNCTION__, __LINE__, accel_denominator);

            value = (long int) accel_denominator;
        }
    } else {
        logger(LOG_LEVEL_WARN, "%s [%u]: XDisplay display is unavailable!\n",
                __FUNCTION__, __LINE__);
    }

    return value;
}

UIOHOOK_API long int hook_get_pointer_acceleration_threshold(void) {
    long int value = -1;
    int accel_numerator, accel_denominator, threshold;

    // Check and make sure we could connect to the x server.
    Display *display = x11_display();
    if (display != NULL) {
        x11.XGetPointerControl(display, &accel_numerator, &accel_denominator, &threshold);
        if (threshold >= 0) {
            logger(LOG_LEVEL_DEBUG, "%s [%u]: XGetPointerControl: %i.\n",
                    __FUNCTION__, __LINE__, threshold);

            value = (long int) threshold;
        }
    } else {
        logger(LOG_LEVEL_WARN, "%s [%u]: XDisplay display is unavailable!\n",
                __FUNCTION__, __LINE__);
    }

    return value;
}

UIOHOOK_API long int hook_get_pointer_sensitivity(void) {
    long int value = -1;
    int accel_numerator, accel_denominator, threshold;

    // Check and make sure we could connect to the x server.
    Display *display = x11_display();
    if (display != NULL) {
        x11.XGetPointerControl(display, &accel_numerator, &accel_denominator, &threshold);
        if (accel_numerator >= 0) {
            logger(LOG_LEVEL_DEBUG, "%s [%u]: XGetPointerControl: %i.\n",
                    __FUNCTION__, __LINE__, accel_numerator);

            value = (long int) accel_numerator;
        }
    } else {
        logger(LOG_LEVEL_WARN, "%s [%u]: XDisplay display is unavailable!\n",
                __FUNCTION__, __LINE__);
    }

    return value;
}

UIOHOOK_API long int hook_get_multi_click_time(void) {
    long int value = 200;
    int click_time;
    bool successful = false;

    // Check and make sure we could connect to the x server.
    Display *display = x11_display();
    if (display != NULL) {
        // Try and acquire the multi-click time from the user defined X defaults.
        if (!successful) {
            char *xprop = x11.XGetDefault(display, "*", "multiClickTime");
            if (xprop != NULL && sscanf(xprop, "%4i", &click_time) == 1) {
                logger(LOG_LEVEL_DEBUG, "%s [%u]: X default 'multiClickTime' property: %i.\n",
                        __FUNCTION__, __LINE__, click_time);

                successful = true;
            }
        }

        if (!successful) {
            char *xprop = x11.XGetDefault(display, "OpenWindows", "MultiClickTimeout");
            if (xprop != NULL && sscanf(xprop, "%4i", &click_time) == 1) {
                logger(LOG_LEVEL_DEBUG, "%s [%u]: X default 'MultiClickTimeout' property: %i.\n",
                        __FUNCTION__, __LINE__, click_time);

                successful = true;
            }
        }
    } else {
        logger(LOG_LEVEL_WARN, "%s [%u]: XDisplay display is unavailable!\n",
                __FUNCTION__, __LINE__);
    }

    if (successful) {
        value = (long int) click_time;
    }

    return value;
}

// Create a shared object destructor.
__attribute__ ((destructor))
void on_library_unload(void) {
    // Disable the event hook.
    //hook_stop();

    // Cleanup.
    unload_input_helper();

    // Closes the shared connection and dlcloses the X11 libraries.
    unload_x11_helper();
}

// Create a shared object constructor.
__attribute__ ((constructor))
void on_library_load(void) {
    // Load the X11 libraries at runtime and open the shared connection (also calls
    // XInitThreads).  Owned here for the whole library lifetime so the public property
    // queries work whether or not the hook is currently running.
    if (load_x11_helper() != UIOHOOK_SUCCESS) {
        logger(LOG_LEVEL_ERROR, "%s [%u]: %s\n",
                __FUNCTION__, __LINE__, "Failed to open shared X11 display!");
    }

    // dlopen dependencies can finalize before our ELF destructor at process exit.
    // Close the shared display while Xlib still owns its threading locks.
    atexit(on_library_unload);
}
