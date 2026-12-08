libUIOHook: Cross-platform keyboard and mouse hooking from userland. 
====================================================================

![build-binaires](https://github.com/kwhat/libuiohook/workflows/build-binaires/badge.svg)

## Compiling
Prerequisites: 
 * [cmake](https://cmake.org)
 * gcc, clang or msvc
 * Linux dependencies:
   * libevdev-dev
   * libudev-dev
   * libwayland-dev
   * libwayland-bin _(provides `wayland-scanner`)_
   * wayland-protocols
   * libx11-dev
   * libx11-xcb-dev
   * libxinerama-dev
   * libxkbcommon-dev
   * libxkbcommon-x11-dev

   X11 and Wayland are used at runtime only if available, so the library still loads and
   runs on a pure X11, pure Wayland, or headless system.

```
$ git clone https://github.com/kwhat/libuiohook
$ cd libuiohook
$ mkdir build && cd build
$ cmake -S .. -D BUILD_SHARED_LIBS=ON -D BUILD_DEMO=ON -DCMAKE_INSTALL_PREFIX=../dist
$ cmake --build . --parallel 2 --target install  
```

### Configuration

|           | option                        | description            | default |
| --------- | ----------------------------- | ---------------------- | ------- | 
| __all__   | BUILD_DEMO:BOOL               | demo applications      | OFF     |
|           | BUILD_SHARED_LIBS:BOOL        | shared library         | ON      |
|           | ENABLE_TEST:BOOL              | testing                | OFF     |
|           | USE_EPOCH_TIME:BOOL           | unix epch event times  | OFF     |
| __OSX__   | USE_APPLICATION_SERVICES:BOOL | framework              | ON      |
|           | USE_IOKIT:BOOL                | framework              | ON      |
|           | USE_APPKIT:BOOL               | obj-c api              | ON      |
| __Win32__ |                               |                        |         |
| __Linux__ | USE_EVDEV:BOOL                | generic input driver   | ON      |
| __*nix__  | USE_XF86MISC:BOOL             | xfree86-misc extension | OFF     |
|           | USE_XINERAMA:BOOL             | xinerama library       | ON      |
|           | USE_XRANDR:BOOL               | xrandt extension       | OFF     |
|           | USE_XT:BOOL                   | x toolkit extension    | ON      |

## Usage
* [Hook Demo](demo/demo_hook.c)
* [Async Hook Demo](demo/demo_hook_async.c)
* [Event Post Demo](demo/demo_post.c)
* [Properties Demo](demo/demo_properties.c)
* [Public Interface](include/uiohook.h)
* Please see the man pages for function documentation.

### Linux touchpads

Touchpads are read directly through libevdev and translated into events for a
virtual mouse. There is no libinput dependency. Supported devices provide either
multitouch slots (type B) or legacy ABS_X/ABS_Y coordinates with BTN_TOUCH.
Unsupported contact formats are left ungrabbed.

The built-in interpretation provides single-finger movement, physical-button
clicking and dragging, one/two/three-finger taps (left/right/middle click),
tap-and-drag, and two-finger vertical/horizontal scrolling. A tap lasts at most
180 ms and travels at most 2 mm; touching again within 250 ms starts a drag.
Pointer motion uses 1000 counts per inch, and scrolling emits one wheel step per
5 mm. Device axis resolutions provide physical distances. When unavailable,
the coordinate ranges are mapped to an assumed 100 by 60 mm surface.

These are fixed defaults; desktop touchpad settings are not imported. Only
hardware-labelled palms are rejected. There is no pressure/size-based palm
rejection, device-specific quirk database, acceleration curve, drag lock,
natural-scrolling setting, or pinch/swipe gesture forwarding. A grabbed touchpad
therefore behaves differently from the desktop's usual touchpad driver. The
virtual mouse may receive additional acceleration from the desktop.

Read access to the input device is required. Forwarding and event consumption
also require a successful device grab and write access to `/dev/uinput`.
Without forwarding permissions, events are observed without grabbing the device;
callbacks still use our interpretation and cannot consume desktop input.
Grabs and shutdown wait for physical keys, buttons and contacts to be released.
Shutdown forwards an active drag's release without callbacks and disables new taps.

On Linux, mouse movement and drag events populate `dx` and `dy` with relative
motion, even when absolute `x` and `y` are clamped at a screen edge. Physical
mice report accumulated evdev device counts; touchpads report distance-scaled motion
with fractional counts carried between frames. Deltas saturate at the public
`int16_t` limits. Press, release, and click events have zero deltas. The hook
demos print both absolute coordinates and relative motion.

Posted absolute moves and drags are mapped from the bounds of the entire desktop,
including monitors with negative origins, to the virtual device's fixed axes.
The layout is checked at most once per monotonic second during posting. The
desktop's virtual-device mapping determines the final cursor position.

For a hardware smoke test, run `build/demo_hook` with the required device access.
Check movement, tap and physical clicks, dragging, both scroll directions, event
consumption in your callback, and normal touchpad operation after stopping the hook.

Hardware-independent unit tests (including touchpad translation) can be run with:

```sh
cmake -S . -B build -DENABLE_TEST=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
```

See [test/README.md](test/README.md) for mock boundaries and platform coverage.

### Wheel event scaling

Wheel movement is `rotation / delta`, with a nonzero `delta`. Windows and evdev
report 120 units per wheel detent; macOS reports 120 units per line, including
fractional line movement from continuous devices. Positive/negative rotation
and vertical/horizontal direction are preserved when posting.

Windows keeps physical wheel movement independent of the configured scroll
line/character count, including when that setting is zero.

Posting rescales movement into each backend's native units, retaining fractional
remainders independently for each axis and scroll type. Invalid directions,
scroll types, or a zero `delta` fail. Native posting uses the receiving desktop's
preferences: Windows applies its current line/page setting; evdev injects wheel
detents; macOS posts line units. Like AWT, macOS and Linux capture unit scrolls;
Windows captures block scrolls when configured for page scrolling. Block means
a page, never pixels. macOS has no native page-scroll injection unit, so posted
block requests fall back to line steps. macOS diagonal scrolling dispatches
one callback for each nonzero axis; consuming either suppresses the original
native event, which contains both axes.

### Enabling uinput on Linux

Run the setup commands below in a root shell. To enable virtual-device forwarding
and event consumption, load the `uinput` kernel module:

```sh
modprobe uinput
```

If the module is unavailable, enable `CONFIG_INPUT_UINPUT` in your kernel or
install your distribution's package containing the module. On systems using
`modules-load.d`, load it automatically at boot with:

```sh
echo uinput > /etc/modules-load.d/libuiohook.conf
```

Give the `input` group access to `/dev/uinput` by creating a udev rule:

```sh
echo 'KERNEL=="uinput", MODE="0660", GROUP="input"' > /etc/udev/rules.d/99-libuiohook.rules
udevadm control --reload-rules
udevadm trigger --action=change --subsystem-match=misc --sysname-match=uinput
udevadm settle
```

Reloading udev rules does not update existing devices, so the targeted trigger
applies the new permissions to an already loaded uinput device.
See the [udevadm documentation](https://www.freedesktop.org/software/systemd/man/latest/udevadm.html).

If the account running the application is not already in the `input` group, add
it below, replacing `your_username` with that account's name. Log out and back in
to that account before restarting the application:

```sh
usermod -aG input your_username
```

From the account running the application, check the device permissions and active
groups:

```sh
ls -l /dev/uinput
id -nG
```

The device should be owned by group `input` with group read/write permissions
(`crw-rw----`). The application also needs read access to the physical
`/dev/input/event*` devices, which commonly belong to the `input` group.

### Windows character translation

`unicode_helper` manages keyboard-layout discovery and cached translations;
`unicode_table` decodes the layout DLL's documented keyboard tables into owned
data. Character lookup does not call `ToUnicode` or alter Windows' dead-key
buffer. Layout changes reset the library's pending dead-key state.

Table pointers are decoded explicitly as 4-byte or 8-byte fields. In a 32-bit
process, validation also tries the WOW64 long-pointer format instead of relying
only on OS architecture detection. Reads must stay within the loaded DLL image
and succeed through `ReadProcessMemory`; normalized data survives unloading the
DLL. Custom layouts whose tables live outside that image are not imported.

Internal character buffer capacities and return values count UTF-16 code units,
not bytes. Translation handles dead-key sequences and ligatures, copies whole
results without splitting them when capacity is short, and leaves state and
output unchanged on insufficient capacity. IME composition remains outside this
static layout-table translation path.

### macOS main-runloop requirements

Keyboard Unicode translation and system-key decoding run on the main thread.
Applications that run the hook on a worker thread must continue servicing the
main runloop. Both conversions use a shared request queue with a fixed Core
Foundation source registered in common modes. A request that has not started
within 250 ms is withdrawn and produces no translated characters/system-key
data; it cannot later access the caller's event or buffer. A conversion already
running finishes before its caller returns.

Call `hook_stop()` before joining the hook thread. Stopping cancels queued
translations before stopping the hook runloop, allowing shutdown even when the
main thread is no longer pumping events. Calls made on the main thread execute
directly. Restart creates a new queue generation so an old source cannot execute
or cancel new work.
