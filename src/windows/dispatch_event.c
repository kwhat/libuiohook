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

#include <uiohook.h>

#include "dispatch_event.h"
#include "input_helper.h"
#include "input_state.h"
#include "logger.h"
#include "numeric_helper.h"

// Signature for mouse events promoted from pen or touch input.
// https://learn.microsoft.com/en-us/windows/win32/tablet/system-events-and-mouse-messages
#ifndef MI_WP_SIGNATURE
#define MI_WP_SIGNATURE 0xFF515700
#endif

#ifndef SIGNATURE_MASK
#define SIGNATURE_MASK  0xFFFFFF00
#endif

// Virtual event pointer.
static uiohook_event uio_event;

// Click count globals.
static unsigned short click_count = 0;
static uint64_t click_time = 0;
static unsigned short int click_button = MOUSE_NOBUTTON;
static POINT last_click;
static POINT last_moved;

// Event dispatch callback.
static dispatcher_t dispatch = NULL;
static void *dispatch_data = NULL;


UIOHOOK_API void hook_set_dispatch_proc(dispatcher_t dispatch_proc, void *user_data) {
    logger(LOG_LEVEL_DEBUG, "%s [%u]: Setting new dispatch callback to %#p.\n",
            __FUNCTION__, __LINE__, dispatch_proc);

    dispatch = dispatch_proc;
    dispatch_data = user_data;
}

#ifdef USE_EPOCH_TIME
static uint64_t get_unix_timestamp(void) {
    FILETIME system_time;

    // Get the local system time in UTC.
    GetSystemTimeAsFileTime(&system_time);

    // Convert the local system time to a Unix epoch in MS.
    // milliseconds = 100-nanoseconds / 10000
    uint64_t timestamp = (((uint64_t) system_time.dwHighDateTime << 32) | system_time.dwLowDateTime) / 10000;

    // Convert Windows epoch to Unix epoch. (1970 - 1601 in milliseconds)
    timestamp -= 11644473600000;

    return timestamp;
}
#endif

// Send out an event if a dispatcher was set.
static void dispatch_event(uiohook_event *const event) {
    if (dispatch != NULL) {
        logger(LOG_LEVEL_DEBUG, "%s [%u]: Dispatching event type %u.\n",
                __FUNCTION__, __LINE__, event->type);

        dispatch(event, dispatch_data);
    } else {
        logger(LOG_LEVEL_WARN, "%s [%u]: No dispatch callback set!\n",
                __FUNCTION__, __LINE__);
    }
}

bool dispatch_hook_enable(uint64_t timestamp) {
    bool consumed = false;

    // FIXME I am not sure where this should live, it use to be with the call to load_input_helper() before refactor.
    if (!GetCursorPos(&last_moved)) {
        logger(LOG_LEVEL_WARN, "%s [%u]: Failed to locate cursor position!\n",
                __FUNCTION__, __LINE__);
    }

    // Populate the hook start event.
    uio_event.time = timestamp;
    uio_event.type = EVENT_HOOK_ENABLED;
    uio_event.mask = 0x00;

    // Fire the hook start event.
    dispatch_event(&uio_event);
    consumed = uio_event.mask & MASK_CONSUMED;

    return consumed;
}

bool dispatch_hook_disable(uint64_t timestamp) {
    bool consumed = false;

    // Populate the hook stop event.
    uio_event.time = timestamp;
    uio_event.type = EVENT_HOOK_DISABLED;
    uio_event.mask = 0x00;

    // Fire the hook stop event.
    dispatch_event(&uio_event);
    consumed = uio_event.mask & MASK_CONSUMED;

    return consumed;
}

bool dispatch_key_press(uint64_t timestamp, KBDLLHOOKSTRUCT *kbhook) {
    bool consumed = false;

    // Check and setup modifiers.
    if      (kbhook->vkCode == VK_LSHIFT)   { set_modifier_mask(MASK_SHIFT_L);     }
    else if (kbhook->vkCode == VK_RSHIFT)   { set_modifier_mask(MASK_SHIFT_R);     }
    else if (kbhook->vkCode == VK_LCONTROL) { set_modifier_mask(MASK_CTRL_L);      }
    else if (kbhook->vkCode == VK_RCONTROL) { set_modifier_mask(MASK_CTRL_R);      }
    else if (kbhook->vkCode == VK_LMENU)    { set_modifier_mask(MASK_ALT_L);       }
    else if (kbhook->vkCode == VK_RMENU)    { set_modifier_mask(MASK_ALT_R);       }
    else if (kbhook->vkCode == VK_LWIN)     { set_modifier_mask(MASK_META_L);      }
    else if (kbhook->vkCode == VK_RWIN)     { set_modifier_mask(MASK_META_R);      }
    else if (kbhook->vkCode == VK_NUMLOCK)  { set_modifier_mask(MASK_NUM_LOCK);    }
    else if (kbhook->vkCode == VK_CAPITAL)  { set_modifier_mask(MASK_CAPS_LOCK);   }
    else if (kbhook->vkCode == VK_SCROLL)   { set_modifier_mask(MASK_SCROLL_LOCK); }

    // Populate key pressed event.
    uio_event.time = timestamp;
    uio_event.type = EVENT_KEY_PRESSED;
    uio_event.mask = get_modifiers();
    if (kbhook->flags & (LLKHF_INJECTED | LLKHF_LOWER_IL_INJECTED)) {
        uio_event.mask |= MASK_EMULATED;
    }

    uio_event.data.keyboard.keycode = vkcode_to_uiocode(kbhook->vkCode, kbhook->flags);
    uio_event.data.keyboard.rawcode = (uint16_t) kbhook->vkCode;
    uio_event.data.keyboard.keychar = CHAR_UNDEFINED;

    logger(LOG_LEVEL_DEBUG, "%s [%u]: Key %#X pressed. (%#X)\n",
            __FUNCTION__, __LINE__,
            uio_event.data.keyboard.keycode, uio_event.data.keyboard.rawcode);

    // Populate key pressed event.
    dispatch_event(&uio_event);
    consumed = uio_event.mask & MASK_CONSUMED;

    // If the pressed event was not consumed...
    if (!consumed) {
        // A layout ligature can contain more than two UTF-16 code units.
        WCHAR buffer[256];

        // If the pressed event was not consumed and a unicode char exists...
        SIZE_T count = vkcode_to_unicode(kbhook->vkCode, buffer, sizeof(buffer) / sizeof(buffer[0]));
        for (unsigned int i = 0; i < count; i++) {
            // Populate key typed event.
            uio_event.time = timestamp;
            uio_event.type = EVENT_KEY_TYPED;
            uio_event.mask = get_modifiers();
            if (kbhook->flags & (LLKHF_INJECTED | LLKHF_LOWER_IL_INJECTED)) {
                uio_event.mask |= MASK_EMULATED;
            }

            uio_event.data.keyboard.keycode = VC_UNDEFINED;
            uio_event.data.keyboard.rawcode = (uint16_t) kbhook->vkCode;
            uio_event.data.keyboard.keychar = buffer[i];

            logger(LOG_LEVEL_DEBUG, "%s [%u]: Key %#X typed. (%lc)\n",
                    __FUNCTION__, __LINE__,
                    uio_event.data.keyboard.keycode, (wint_t) uio_event.data.keyboard.keychar);

            // Fire key typed event.
            dispatch_event(&uio_event);
            consumed = uio_event.mask & MASK_CONSUMED;
        }
    }

    return consumed;
}

bool dispatch_key_release(uint64_t timestamp, KBDLLHOOKSTRUCT *kbhook) {
    bool consumed = false;

    // Check and setup modifiers.
    if      (kbhook->vkCode == VK_LSHIFT)   { unset_modifier_mask(MASK_SHIFT_L);     }
    else if (kbhook->vkCode == VK_RSHIFT)   { unset_modifier_mask(MASK_SHIFT_R);     }
    else if (kbhook->vkCode == VK_LCONTROL) { unset_modifier_mask(MASK_CTRL_L);      }
    else if (kbhook->vkCode == VK_RCONTROL) { unset_modifier_mask(MASK_CTRL_R);      }
    else if (kbhook->vkCode == VK_LMENU)    { unset_modifier_mask(MASK_ALT_L);       }
    else if (kbhook->vkCode == VK_RMENU)    { unset_modifier_mask(MASK_ALT_R);       }
    else if (kbhook->vkCode == VK_LWIN)     { unset_modifier_mask(MASK_META_L);      }
    else if (kbhook->vkCode == VK_RWIN)     { unset_modifier_mask(MASK_META_R);      }
    else if (kbhook->vkCode == VK_NUMLOCK)  { unset_modifier_mask(MASK_NUM_LOCK);    }
    else if (kbhook->vkCode == VK_CAPITAL)  { unset_modifier_mask(MASK_CAPS_LOCK);   }
    else if (kbhook->vkCode == VK_SCROLL)   { unset_modifier_mask(MASK_SCROLL_LOCK); }

    // Populate key pressed event.
    uio_event.time = timestamp;
    uio_event.type = EVENT_KEY_RELEASED;
    uio_event.mask = get_modifiers();
    if (kbhook->flags & (LLKHF_INJECTED | LLKHF_LOWER_IL_INJECTED)) {
        uio_event.mask |= MASK_EMULATED;
    }

    uio_event.data.keyboard.keycode = vkcode_to_uiocode(kbhook->vkCode, kbhook->flags);
    uio_event.data.keyboard.rawcode = (uint16_t) kbhook->vkCode;
    uio_event.data.keyboard.keychar = CHAR_UNDEFINED;

    logger(LOG_LEVEL_DEBUG, "%s [%u]: Key %#X released. (%#X)\n",
            __FUNCTION__, __LINE__,
            uio_event.data.keyboard.keycode, uio_event.data.keyboard.rawcode);

    // Fire key released event.
    dispatch_event(&uio_event);
    consumed = uio_event.mask & MASK_CONSUMED;

    return consumed;
}

bool dispatch_button_press(uint64_t timestamp, MSLLHOOKSTRUCT *mshook, uint16_t button) {
    bool consumed = false;

    // Track the number of clicks, the button must match the previous button.
    if (button == click_button && (long int) (timestamp - click_time) <= hook_get_multi_click_time()) {
        if (click_count < USHRT_MAX) {
            click_count++;
        } else {
            logger(LOG_LEVEL_WARN, "%s [%u]: Click count overflow detected!\n",
                    __FUNCTION__, __LINE__);
        }
    } else {
        // Reset the click count.
        click_count = 1;

        // Set the previous button.
        click_button = button;
    }

    // Save this events time to calculate the click_count.
    click_time = timestamp;

    // Store the last click point.
    last_click.x = mshook->pt.x;
    last_click.y = mshook->pt.y;

    // Populate mouse pressed event.
    uio_event.time = timestamp;
    uio_event.type = EVENT_MOUSE_PRESSED;
    uio_event.mask = get_modifiers();
    if (mshook->flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED)) {
        uio_event.mask |= MASK_EMULATED;
    }
    if ((mshook->dwExtraInfo & SIGNATURE_MASK) == MI_WP_SIGNATURE) {
        uio_event.mask |= MASK_TOUCHED;
    }

    uio_event.data.mouse.button = button;
    uio_event.data.mouse.clicks = click_count;

    uio_event.data.mouse.x = clamp_int16(mshook->pt.x);
    uio_event.data.mouse.y = clamp_int16(mshook->pt.y);
    uio_event.data.mouse.dx = 0;
    uio_event.data.mouse.dy = 0;

    logger(LOG_LEVEL_DEBUG, "%s [%u]: Button %u  pressed %u time(s). (%u, %u)\n",
            __FUNCTION__, __LINE__,
            uio_event.data.mouse.button, uio_event.data.mouse.clicks,
            uio_event.data.mouse.x, uio_event.data.mouse.y);

    // Fire mouse pressed event.
    dispatch_event(&uio_event);
    consumed = uio_event.mask & MASK_CONSUMED;

    return consumed;
}

bool dispatch_button_release(uint64_t timestamp, MSLLHOOKSTRUCT *mshook, uint16_t button) {
    bool consumed = false;

    // Populate mouse released event.
    uio_event.time = timestamp;
    uio_event.type = EVENT_MOUSE_RELEASED;
    uio_event.mask = get_modifiers();
    if (mshook->flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED)) {
        uio_event.mask |= MASK_EMULATED;
    }
    if ((mshook->dwExtraInfo & SIGNATURE_MASK) == MI_WP_SIGNATURE) {
        uio_event.mask |= MASK_TOUCHED;
    }

    uio_event.data.mouse.button = button;
    uio_event.data.mouse.clicks = click_count;

    uio_event.data.mouse.x = clamp_int16(mshook->pt.x);
    uio_event.data.mouse.y = clamp_int16(mshook->pt.y);
    uio_event.data.mouse.dx = 0;
    uio_event.data.mouse.dy = 0;

    logger(LOG_LEVEL_DEBUG, "%s [%u]: Button %u released %u time(s). (%u, %u)\n",
            __FUNCTION__, __LINE__,
            uio_event.data.mouse.button, uio_event.data.mouse.clicks,
            uio_event.data.mouse.x, uio_event.data.mouse.y);

    // Fire mouse released event.
    dispatch_event(&uio_event);
    consumed = uio_event.mask & MASK_CONSUMED;

    // If the pressed event was not consumed...
    if (!consumed && last_click.x == mshook->pt.x && last_click.y == mshook->pt.y) {
        // Populate mouse clicked event.
        uio_event.time = timestamp;
        uio_event.type = EVENT_MOUSE_CLICKED;
        uio_event.mask = get_modifiers();
        if (mshook->flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED)) {
            uio_event.mask |= MASK_EMULATED;
        }

        uio_event.data.mouse.button = button;
        uio_event.data.mouse.clicks = click_count;
        uio_event.data.mouse.x = clamp_int16(mshook->pt.x);
        uio_event.data.mouse.y = clamp_int16(mshook->pt.y);
        uio_event.data.mouse.dx = 0;
        uio_event.data.mouse.dy = 0;

        logger(LOG_LEVEL_DEBUG, "%s [%u]: Button %u clicked %u time(s). (%u, %u)\n",
                __FUNCTION__, __LINE__,
                uio_event.data.mouse.button, uio_event.data.mouse.clicks,
                uio_event.data.mouse.x, uio_event.data.mouse.y);

        // Fire mouse clicked event.
        dispatch_event(&uio_event);
        consumed = uio_event.mask & MASK_CONSUMED;
    }

    // Reset the number of clicks.
    if (button == click_button && (long int) (timestamp - click_time) > hook_get_multi_click_time()) {
        // Reset the click count.
        click_count = 0;
    }

    return consumed;
}


bool dispatch_mouse_move(uint64_t timestamp, MSLLHOOKSTRUCT *mshook) {
    bool consumed = false;

    // We received a mouse move event with the mouse actually moving.
    // This verifies that the mouse was moved after being depressed.
    if (last_click.x != mshook->pt.x || last_click.y != mshook->pt.y) {
        // Reset the click count.
        if (click_count != 0 && (long) (timestamp - click_time) > hook_get_multi_click_time()) {
            click_count = 0;
        }

        // Populate mouse move event.
        uio_event.time = timestamp;
        uio_event.mask = get_modifiers();
        if (mshook->flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED)) {
            uio_event.mask |= MASK_EMULATED;
        }
        if ((mshook->dwExtraInfo & SIGNATURE_MASK) == MI_WP_SIGNATURE) {
            uio_event.mask |= MASK_TOUCHED;
        }

        // Check the modifier mask range for MASK_BUTTON1 - 5.
        bool mouse_dragged = uio_event.mask & (MASK_BUTTON1 | MASK_BUTTON2 | MASK_BUTTON3 | MASK_BUTTON4 | MASK_BUTTON5);
        if (mouse_dragged) {
            // Create Mouse Dragged event.
            uio_event.type = EVENT_MOUSE_DRAGGED;
        } else {
            // Create a Mouse Moved event.
            uio_event.type = EVENT_MOUSE_MOVED;
        }

        uio_event.data.mouse.button = MOUSE_NOBUTTON;
        uio_event.data.mouse.clicks = click_count;
        uio_event.data.mouse.x = clamp_int16(mshook->pt.x);
        uio_event.data.mouse.y = clamp_int16(mshook->pt.y);
        uio_event.data.mouse.dx = clamp_int16((int64_t) mshook->pt.x - last_moved.x);
        uio_event.data.mouse.dy = clamp_int16((int64_t) mshook->pt.y - last_moved.y);
        last_moved = mshook->pt;

        logger(LOG_LEVEL_DEBUG, "%s [%u]: Mouse %s to %i, %i (dx=%i, dy=%i).\n",
                __FUNCTION__, __LINE__,
                mouse_dragged ? "dragged" : "moved",
                uio_event.data.mouse.x, uio_event.data.mouse.y,
                uio_event.data.mouse.dx, uio_event.data.mouse.dy);

        // Fire mouse move event.
        dispatch_event(&uio_event);
        consumed = uio_event.mask & MASK_CONSUMED;
    }

    return consumed;
}

bool dispatch_mouse_wheel(uint64_t timestamp, MSLLHOOKSTRUCT *mshook, uint8_t direction) {
    bool consumed = false;

    // Track the number of clicks.
    // Reset the click count and previous button.
    click_count = 0;
    click_button = MOUSE_NOBUTTON;

    // Populate mouse wheel event.
    uio_event.time = timestamp;
    uio_event.type = EVENT_MOUSE_WHEEL;
    uio_event.mask = get_modifiers();
    if (mshook->flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED)) {
        uio_event.mask |= MASK_EMULATED;
    }

    uio_event.data.wheel.x = clamp_int16(mshook->pt.x);
    uio_event.data.wheel.y = clamp_int16(mshook->pt.y);

    /* The GET_WHEEL_DELTA_WPARAM(mshook->mouseData) macro returns the high-order word of mouseData which represents
     * the wheel delta.
     * A positive value indicates that the wheel was rotated forward, away from the user.
     * A negative value indicates that the wheel was rotated backward, toward the user.
     * One wheel click is defined as WHEEL_DELTA, which is 120. */
    uio_event.data.wheel.rotation = (int16_t) GET_WHEEL_DELTA_WPARAM(mshook->mouseData);
    uio_event.data.wheel.delta = WHEEL_DELTA;

    UINT uiAction = SPI_GETWHEELSCROLLLINES;
    if (direction == WHEEL_HORIZONTAL_DIRECTION) {
        uiAction = SPI_GETWHEELSCROLLCHARS;
    }

    UINT wheel_amount = 3;
    if (!SystemParametersInfo(uiAction, 0, &wheel_amount, 0)) {
        logger(LOG_LEVEL_WARN, "%s [%u]: SystemParametersInfo() failed; using the default scroll amount.\n",
                __FUNCTION__, __LINE__);
        wheel_amount = 3;
    }
    if (wheel_amount == WHEEL_PAGESCROLL) {
        /* If this number is WHEEL_PAGESCROLL, a wheel roll should be interpreted as clicking once in the page
         * down or page up regions of the scroll bar. */

        uio_event.data.wheel.type = WHEEL_BLOCK_SCROLL;
    } else {
        /* If this number is 0, no scrolling should occur.
         * If the number of lines to scroll is greater than the number of lines viewable, the scroll operation
         * should also be interpreted as a page down or page up operation. */

        uio_event.data.wheel.type = WHEEL_UNIT_SCROLL;
    }

    // Set the direction based on what event was received.
    uio_event.data.wheel.direction = direction;

    logger(LOG_LEVEL_DEBUG, "%s [%u]: Mouse wheel %i / %u of type %u in the %u direction at %u, %u.\n",
            __FUNCTION__, __LINE__,
            uio_event.data.wheel.rotation, uio_event.data.wheel.delta,
            uio_event.data.wheel.type, uio_event.data.wheel.direction,
            uio_event.data.wheel.x, uio_event.data.wheel.y);

    // Fire mouse wheel event.
    dispatch_event(&uio_event);
    consumed = uio_event.mask & MASK_CONSUMED;

    return consumed;
}
