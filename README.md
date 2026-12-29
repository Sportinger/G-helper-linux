# G-Helper Linux

A lightweight Qt/QML control tool for ASUS ROG laptops on Linux, inspired by [G-Helper](https://github.com/seerge/g-helper) for Windows.

![License](https://img.shields.io/badge/License-GPL--3.0-blue)

| Main window | Fan presets |
|---|---|
| ![Main window](docs/screenshot-main.png) | ![Fan presets](docs/screenshot-fans.png) |

## Features

- **Modes**: Silent, Balanced, Turbo and Custom. A mode sets fans and power together; you choose which presets it uses.
- **Fan presets**: edit the CPU and GPU curve, add your own presets, or leave the fans to the firmware. The window shows whether the laptop really runs the curve.
- **Power presets**: CPU and GPU watt limits, kept separately for charger and battery.
- Fans and power can be chosen independently. Any combination that isn't one of the modes becomes **Custom**, which remembers your last own combination.
- **Automatic mode** (optional): another mode on battery than on the charger.
- **GPU**: Eco, Standard, Ultimate and Optimized. Takes effect after a restart.
- **dGPU status**: shows whether the NVIDIA GPU really has no power and which apps keep it awake; apps can be pinned to the iGPU.
- **NVIDIA only on demand** (optional): apps that wake the dGPU are moved to the iGPU from their next start on. Games, CUDA programs and apps you allow keep using NVIDIA.
- **Keyboard and Slash lighting**, **battery charge limit**, **tray icon**.

Fn+F5 and `asusctl` keep working; the app follows changes made there.

## Requirements

- An ASUS ROG laptop with [asusctl](https://gitlab.com/asus-linux/asusctl) (asusd 6.4 or newer)
- A kernel with the `asus-armoury` driver for GPU modes and power limits
- Qt 6 (Core, Gui, Qml, Quick, QuickControls2, DBus, Widgets), CMake, Ninja
- `supergfxctl` is only used as a fallback for GPU modes when `asus-armoury` is missing

Developed and tested on a ROG Zephyrus G14 (GA403WW) with Ubuntu and GNOME.

## Building

```bash
# Arch
sudo pacman -S qt6-base qt6-declarative cmake ninja
# Ubuntu
sudo apt install qt6-base-dev qt6-declarative-dev qml6-module-qtquick-controls qml6-module-qtquick-layouts cmake ninja-build

cmake -S . -B build -G Ninja
cmake --build build
./build/g-helper-linux
```

## GNOME: open with one click

GNOME always shows the menu when you click a tray icon, and on Wayland it doesn't let apps choose where their window
appears. The small extension in `desktop/gnome-extension` changes both: a left click opens G-Helper in the corner below
the icon (another click hides it), a right click shows the menu. The editor opens to the left of the main window.

```bash
mkdir -p ~/.local/share/gnome-shell/extensions
cp -r desktop/gnome-extension/* ~/.local/share/gnome-shell/extensions/
# Log out and in, then:
gnome-extensions enable g-helper-linux@sportinger.github.io
```

## Tests

```bash
ctest --test-dir build -j6 --output-on-failure
```

They run on a private D-Bus against a stand-in for asusd and never change settings of the laptop.
Needs `python3-dbus` and `python3-gi`.

`tests/private_bus.sh tests/gnome_sandbox.sh "$PWD/build/g-helper-linux"` additionally runs the app in an invisible GNOME Shell of its own.
Use it after every change to the tray icon or the GNOME extension.

## Credits

- [G-Helper](https://github.com/seerge/g-helper) by seerge
- [asusctl](https://gitlab.com/asus-linux/asusctl) by the asus-linux team

## License

[GPL-3.0](LICENSE)
