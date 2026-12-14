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

#ifndef _included_dispatch_event
#define _included_dispatch_event

#include <linux/input.h>
#include <stdbool.h>
#include <uiohook.h>

/* Dispatch the hook-enabled notification. */
extern void dispatch_hook_enabled(void);

/* Dispatch the hook-disabled notification. */
extern void dispatch_hook_disabled(void);

/* Translate and dispatch a key press and any resulting typed characters; return whether the event
 * was consumed. */
extern bool dispatch_key_press(struct input_event *const ev);

/* Translate and dispatch a key release; return whether the event was consumed. */
extern bool dispatch_key_release(struct input_event *const ev);

/* Mouse dispatch combines source_mask with modifiers for the event and any synthesized click. */

/* Reset drag tracking, update click tracking, and dispatch a mouse-button press; return whether the
 * event was consumed. */
extern bool dispatch_mouse_press(struct input_event *const ev, uint16_t button, uint32_t source_mask);

/* Dispatch a mouse-button release and synthesize a click when no drag occurred; return whether the
 * event was consumed. */
extern bool dispatch_mouse_release(struct input_event *const ev, uint16_t button, uint32_t source_mask);

/* Dispatch pointer motion with the supplied relative deltas as a move or drag event; return whether
 * the event was consumed. */
extern bool dispatch_mouse_move(struct input_event *const ev, int dx, int dy, uint32_t source_mask);

/* Dispatch wheel motion with the supplied rotation and direction; return whether the event was
 * consumed. */
extern bool dispatch_mouse_wheel(struct input_event *const ev, int16_t rotation, uint8_t direction, uint32_t source_mask);

#endif
