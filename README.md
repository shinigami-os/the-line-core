# The Line Core

The native half of [The Line](https://github.com/shinigami-os/the-line): a Qt 6 QML plugin (`TheLine.Core`) that does
the heavy, steady work (reading `/proc` and the hwmon sensors, the backlight, cava's bars) on threads of its own and
hands the shell's GUI thread only finished, changed values. The shell keeps its QML services as thin wrappers, so
nothing that draws needs to know it is there.

| Type | Replaces |
|---|---|
| `SystemSampler` | four blocking `FileView` reads and the JS parsing of `/proc`, plus the `sh` that forked ~50 `cat`s per sensor round |
| `BacklightReader` | `brightnessctl -m` spawned every second |
| `CavaReader` | cava's 60 lines a second split and mapped in JS |

## Build

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    sudo cmake --install build --prefix /usr     # lands in /usr/lib/qt6/qml/TheLine/Core

Needs Qt 6.5 or later (`qt6-qtdeclarative-dev`). Used with `import TheLine.Core`.
