# Steam Controller Quick Access Remap

Turns the Quick Access button (the "..." one) on the new Steam Controller into a
keyboard key of your choice. The default is F12, so it takes Steam screenshots.

I will never, ever use the Quick Access menu, and Steam reads the controller
directly, so ordinary key remappers can't take the button away from it. This hides
the button from Steam inside the kernel and presses your key on a virtual keyboard
instead. Everything else on the controller is passed through untouched.

It remaps that one button and nothing else. It sits in the system tray, where you
can change the key or quit. Quit, and the button goes back to normal.

**Status:** early release, built for my own machine: Arch, KDE Plasma, Wayland.
It works there with the wireless puck and the default F12. Wired, Bluetooth and
several controllers at once are supported in the code but not tested yet, and
neither are other desktops.

## Requirements

- Linux 6.11 or newer, x86-64, built with `CONFIG_HID_BPF`, `CONFIG_DEBUG_INFO_BTF`
  and `CONFIG_INPUT_UINPUT`. Arch's stock kernels have them.
- Write access to `/dev/uinput` for your user. On Arch, the `steam-devices` package
  sets this up.
- To build: GCC 15 or newer, Clang, make, pkgconf, libbpf, Qt 6 and libcap.

On Arch:

```
sudo pacman -S --needed base-devel clang libbpf qt6-base libcap steam-devices
```

## Install

```
git clone https://github.com/tstambaugh92/SteamControllerQuickAccessRemap.git
cd SteamControllerQuickAccessRemap
make install
```

Run it **without** sudo. It builds the program, asks for a folder (leave it blank for
`~/.local/bin`), and asks for your password once.

Start **Quick Access Remap** from your app launcher, or run `quick-access-remap` if
the folder is in your PATH. Click the tray icon and choose **Change key** to pick a
different key.

To start it at login, add it in KDE's System Settings under Autostart.

To update, quit it from the tray, then run `git pull` and `make install` again.

## Uninstall

Quit it from the tray, then:

```
make uninstall
```

This removes the program and its launcher entry. Your key setting stays in
`~/.config/quick-access-remap`; delete that folder too if you want it gone.

## Why does the install ask for root?

For exactly one command:

```
sudo setcap cap_bpf,cap_perfmon=ep <folder>/quick-access-remap-helper
```

Hiding the button from Steam means loading a small filter (HID-BPF) into the kernel,
and Linux doesn't let ordinary programs do that. This command gives one small helper
program permission to do it, so nothing has to run as root and you aren't asked for a
password at every launch.

- The tray app gets no special permissions. Only the helper does.
- Those are still powerful permissions: they allow loading BPF programs and reading
  kernel data. That's why the helper is kept small.
- The permissions belong to that exact file, so every reinstall asks again.

## Why is there no binary to download?

Because it needs elevated permissions, and y'all need to be responsible with your
machines and at least pretend to be reviewing things.

Running `setcap` on a mystery binary from a stranger is a bad habit. The source is
short. These are the parts worth pretending to read:

| File | What it does |
| --- | --- |
| [`src/qam.bpf.c`](src/qam.bpf.c) | The filter that runs in the kernel |
| [`src/helper.c`](src/helper.c) | The program that gets the permissions |
| [`install.sh`](install.sh) | The only place sudo is used |
| [`src/tray.cpp`](src/tray.cpp) | The tray app, no special permissions |

## License

Do whatever you want; no warranty granted, no liability accepted for use.

Fuck ass Claude said I needed a license for this one part, so here:
[`src/qam.bpf.c`](src/qam.bpf.c), and only that file, is
[GPL-2.0-only](LICENSES/GPL-2.0-only.txt), because the kernel refuses to load the
filter without a GPL-compatible license.
