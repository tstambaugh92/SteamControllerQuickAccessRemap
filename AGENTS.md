# SteamControllerQuickAccessRemap

## Goal

Turn the new Steam Controller's Quick Access (QAM, "...") button into a normal
keyboard key (default F12, for screenshots), and stop Steam from ever seeing the
original button. Everything else about the controller and Steam Input must keep
working untouched: gyro, trackpads, paddles, haptics.

- One user, one machine: Arch, KDE Plasma, Wayland. GNOME and X11 are irrelevant.
- One button only. This is not a general remapper; do not add multi-mapping.
- Lives in the KDE system tray. Clicking it gives: change key (press-a-key
  listener) and quit.
- Every connected Steam Controller is handled at once, including hotplug.
- As few dependencies as possible, only what is already installed.

## Direction

Steam reads the controller from `hidraw`, so grabbing evdev devices is useless.
HID-BPF runs inside the kernel *before* hidraw gets the report, so the button bit
can be cleared there.

```
controller -> kernel HID core -> [qam.bpf.c: clear QAM bit] -> hidraw -> Steam
                                          |
                                          | ring buffer (press / release)
                                          v
                          helper.c (cap_bpf, cap_perfmon) -- stdout pipe --> tray.cpp (user)
                                                                               |
                                                                               v
                                                                   uinput virtual keyboard
```

| File | Role |
| --- | --- |
| `src/qam.bpf.c` | HID-BPF filter. One instance is loaded per HID interface. |
| `src/helper.c`  | Only privileged part. Finds controllers, loads the filter, prints events. |
| `src/tray.cpp`  | Qt6 tray icon, key listener, settings, virtual keyboard. Unprivileged. |

Stack: C + libbpf, C++ + Qt6 Widgets, plain Makefile. No moc, bpftool, or
generated `vmlinux.h`.

## Protocol facts

Source: SDL `SDL_hidapi_steam_triton.c` and `steam/controller_structs.h`.

- Vendor `28de`. Products: `1302` wired, `1303` Bluetooth, `1304`/`1305` puck.
- A puck has one HID interface per controller slot: USB interfaces 2 to 5.
- State reports: `0x42` (standard), `0x45` (named BLE by SDL), `0x47` (newer, with
  timestamps). Handle all three, not just `0x45`.
- Layout: byte 0 report ID, byte 1 sequence, bytes 2-5 little-endian buttons.
  QAM is `0x00000010`, so bit `0x10` of byte 2 in all three.
- Wireless status: reports `0x46` and `0x79`; byte 1 == 1 means disconnected.

## Rules

- Fail safe: the BPF link belongs to the helper process, and the helper exits when
  its stdin closes. If anything dies, the controller returns to stock behaviour.
- Never leave the key stuck down: release on disconnect, unplug, key change,
  helper exit, and quit.
- Never add an `hid_rdesc_fixup`; it would reconnect the controller mid-game.
- Keep the helper tiny. No UI, config, or key injection in it.
- Do not run, install, or attach anything without the user's go-ahead. They may be
  in a game. Building with `make` is always fine.

## Build and status

```
make                  # build only, no privileges
make install          # asks for a folder (default ~/.local/bin); run without sudo
quick-access-remap    # start
```

Early release. Not yet confirmed on hardware:

- the kernel verifier accepting the filter with only `cap_bpf` and `cap_perfmon`
- which report ID the puck really sends, and that Steam stops seeing the button
- two controllers at once, and Bluetooth
