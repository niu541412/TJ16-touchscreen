# TJ16 Touchscreen

[中文说明](README.md)

This is software that enables touch input on macOS when using the Lenovo
[Tianjiao 16 all-in-one](https://item.lenovo.com.cn/product/1022310.html) as an
external display. The touchscreen is manufactured by ELAN. This project does not
make the external display a native macOS touchscreen, but it can read HID touch
data from the panel and simulate mouse clicks, drags, two-finger scrolling, and
a few common system gestures on the mapped display.

Known supported touch device information:

- USB Vendor ID: `0x04f3`
- USB Product ID: `0x2f05`
- Device name: `ELAN Touchscreen`
- Confirmed maximum touch points: 10

## Features

Supported input mapping:

- One finger: left click / drag.
- Two fingers: right click / scroll, enabled with `--two-finger` or the menu bar
  app option.
- Three/four-finger system gestures, enabled with `--system-gestures` or the
  menu bar app option.

System gesture mapping:

- Three/four-finger swipe up: opens Mission Control.
- Three/four-finger swipe down: posts `Control-Down` for App Expose.
- Three/four-finger swipe left: posts `Control-Left` to move to the previous
  Space.
- Three/four-finger swipe right: posts `Control-Right` to move to the next
  Space.
- Three/four-finger pinch in: opens Launchpad; newer macOS versions may use
  `Apps` instead.
- Three/four-finger pinch out: posts `F11` for Show Desktop.

These are not native macOS trackpad gestures. They are simulated with mouse
events, keyboard shortcuts, and system apps.

## Build

Build the command-line tool:

```sh
make
```

The binary is written to:

```sh
.build/tjtouch
```

Build the menu bar app:

```sh
make clean
make app
```

The app bundle is written to:

```sh
.build/TJTouch.app
```

Open the app:

```sh
open .build/TJTouch.app
```

To build a universal Apple Silicon + Intel bundle:

```sh
make clean
make app ARCHFLAGS="-arch arm64 -arch x86_64"
```

The menu bar app targets macOS 10.13 or newer.

## Menu Bar App

Open `.build/TJTouch.app`. A `TJ` icon appears in the menu bar. The menu can:

- Start / stop the touch bridge.
- Request permissions.
- Select the display, or use `Auto` to pick the likely touchscreen display.
- Enable two-finger right click / scroll.
- Enable system gestures.
- Start the bridge automatically when the app opens.

The app bundles the native helper at
`TJTouch.app/Contents/Resources/tjtouch-helper`. It does not install a kernel
extension or DriverKit extension, so uninstalling is just deleting the app.

## Commands

Check or request macOS HID permissions:

```sh
.build/tjtouch access
```

List active displays and their `--display` indexes:

```sh
.build/tjtouch displays
```

List the matching ELAN touch device:

```sh
.build/tjtouch list
```

Probe raw touch reports:

```sh
.build/tjtouch probe
```

Run touch mapping:

```sh
.build/tjtouch run
```

Useful flags:

```sh
.build/tjtouch run --display auto
.build/tjtouch run --display 1
.build/tjtouch run --display 1 --invert-x
.build/tjtouch run --display 1 --invert-y
.build/tjtouch run --display 1 --invert-x --invert-y
.build/tjtouch run --display 1 --two-finger
.build/tjtouch run --display 1 --two-finger --system-gestures
.build/tjtouch run --display 1 --two-finger --system-gestures --verbose
```

`--display auto` chooses a display automatically. The heuristic is: use the only
display when there is one; prefer a non-main display when there are multiple;
if there are multiple non-main displays, compare the touchscreen aspect ratio
with display aspect ratios. This is not a native macOS device-to-display binding,
so if auto chooses incorrectly, select the display manually in the app menu or
with `--display`.

## macOS Permissions

macOS grants privacy permissions based on the identity of the process that
launches the program. Running from Terminal, from VS Code/Codex, and from the
app may be treated as different apps by macOS.

For the menu bar app:

1. Open `.build/TJTouch.app`.
2. Choose `Request Permissions` from the menu.
3. Grant permissions when macOS prompts.

The app/helper may need:

- System Settings > Privacy & Security > Input Monitoring
- System Settings > Privacy & Security > Accessibility
- System Settings > Privacy & Security > Automation > System Events

For a locally built unsigned app, macOS may show two Accessibility entries:
`TJTouch.app` and `TJTouch.app/Contents/MacOS/TJTouch`. This is a common TCC
identity quirk. Grant the entry macOS prompts for.

For the command-line tool, `probe` needs Input Monitoring permission:

1. Open System Settings.
2. Go to Privacy & Security > Input Monitoring.
3. Enable the terminal app you use to run `.build/tjtouch`.
4. Restart that terminal app.

`run` also needs Accessibility permission:

1. Open System Settings.
2. Go to Privacy & Security > Accessibility.
3. Enable the same terminal app.
4. Restart that terminal app.

If you still see:

```text
IOHIDManagerOpen failed: 0xe00002e2
```

macOS is still blocking HID input access for the current process. Run:

```sh
.build/tjtouch access
```

from the same terminal app, then follow the System Settings prompt.

## FAQ

### Touch coordinates are flipped. What should I try?

Try:

```sh
.build/tjtouch run --display 1 --invert-x
.build/tjtouch run --display 1 --invert-y
.build/tjtouch run --display 1 --invert-x --invert-y
```

### Auto display selection is wrong. What should I do?

List displays:

```sh
.build/tjtouch displays
```

Then select one manually:

```sh
.build/tjtouch run --display 1
```

Or choose a specific display from the menu bar app's `Display` menu.

### System gestures do not work in the app.

Make sure `System Gestures` is enabled in the app menu, and grant:

- Accessibility
- Automation > System Events

If you recently changed permissions, quit and reopen the app:

```sh
pkill TJTouch
open .build/TJTouch.app
```

### Two-finger scrolling or multi-finger gestures trigger incorrectly.

Use verbose mode to inspect recognition:

```sh
.build/tjtouch run --display 1 --two-finger --system-gestures --verbose
```

If the thresholds do not fit your panel, tune constants in `src/tjtouch.c`, such
as:

- `TWO_FINGER_TAP_MOVE_LIMIT`
- `TWO_FINGER_SCROLL_STEP`
- `SYSTEM_GESTURE_TRIGGER_DISTANCE`
- `SYSTEM_PINCH_TRIGGER_DISTANCE`

## Icons

The app icon and menu bar icon are generated from `image.png`. Generated assets
are stored in:

```text
packaging/assets/
packaging/TJTouch.iconset/
```

The menu bar icon is a macOS template icon: the cyan body becomes the system
menu bar color, and the yellow strokes are cut out as transparent holes.

## Implementation Notes

This project uses a user-space HID path: it reads reports from the ELAN
touchscreen and simulates mouse events and shortcuts with CoreGraphics and
System Events. It does not install a system driver, modify the kernel, or make
macOS apps see the display as a native multitouch screen.

## Acknowledgements

Most of this code was designed, implemented, and iterated with help from Codex.
Thanks to Codex for the patient debugging, macOS permission detours, gesture
tuning, app wrapper work, and all the small paper cuts along the way.
