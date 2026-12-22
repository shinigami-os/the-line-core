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
| `BluetoothAgent` | nothing: answers BlueZ's pairing questions (PIN, passkey, confirmation) over D-Bus |

## Build

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    sudo cmake --install build --prefix /usr     # lands where Qt looks for QML modules: /usr/lib/qt6/qml/TheLine/Core
                                                 # (Kira, Arch), /usr/lib/x86_64-linux-gnu/qt6/qml/TheLine/Core (Debian, Ubuntu)

Needs Qt 6.5 or later (`qt6-qtdeclarative-dev`). Used with `import TheLine.Core`.

## Versions

`TheLine.Core` 1.1 adds `SystemSampler.prepare()` and `publish()`: a sample taken a moment before it is wanted, whose figures
change nothing until `publish()` (so they land in the same frame as the clock's new second). A shell that needs it imports
`TheLine.Core 1.1`; an older plugin then fails at once with `module "TheLine.Core" version 1.1 is not installed`.
Sensors are found once and read through open file descriptors: at rest only the CPU's and GPU's inputs (about 0.2 ms a
sample on a 16-thread laptop, 9 ms before), all of them while the dashboard shows the list.

`TheLine.Core` 1.2 adds `BluetoothAgent`.

## Tests

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DTHELINECORE_TESTS=ON
    cmake --build build && ctest --test-dir build --output-on-failure

`SystemSampler` has a `root` property, a folder that stands for `/`: the tests build a `/proc` and a `/sys/class/hwmon` in a
temporary folder and check the load from two samples, guest time, memory, uptime, the sensors at rest and in the list,
a sensor that went away, duplicate names, and that a prepared sample waits for `publish()`.

`BluetoothAgent` is tested against a stand-in for BlueZ on a private bus (needs `dbus-daemon`).
