# OpenRGB ELK/MELK Bluetooth plugin

An OpenRGB 1.x plugin for two ELK-BLEDOM / MELK-OA10 Bluetooth LE LED strip controllers on Linux. Each strip appears as a separate, single-zone RGB device. An optional stereo audio effect reads the default PulseAudio/PipeWire output monitor: left audio drives a blue/cyan strip, right audio drives an orange strip.

## Status and limits

Tested with two MELK-OA10 controllers, OpenRGB 1.0+ and Qt 6 on Nobara Linux. Color writes, BLE connections and stereo audio capture were verified on that setup. The audio effect changes color intensity every 100 ms. **It does not control the number of illuminated LEDs:** the tested controllers kept the visible bar at a fixed height as volume changed. No per-pixel control is claimed. The plugin has not been tested on other models or operating systems.

When OpenRGB exits, the plugin sends the power-off command to both BLE strips and gives the writes a short time to complete. This includes a normal Linux shutdown when OpenRGB receives SIGTERM and exits cleanly. On the next connection, it explicitly powers the strips on and restores the music color frame before continuing the VU effect.

## Requirements

- OpenRGB 1.x with plugin API version 5, built with Qt 6
- Qt 6 Core, Widgets and Bluetooth development packages
- CMake 3.16+ and a C++17 compiler
- BlueZ on Linux; `parec` for the optional audio effect
- OpenRGB source tree matching your installed OpenRGB build

## Build and install

```sh
cmake -S . -B build -DOPENRGB_SOURCE_DIR=/path/to/OpenRGB
cmake --build build -j
mkdir -p ~/.config/OpenRGB/plugins
cp build/OpenRGBElkBledomPlugin.so ~/.config/OpenRGB/plugins/
```

Restart OpenRGB. Open **Settings → Plugins → ELK/MELK**, enter the Bluetooth MAC addresses of the left and right controllers, and connect each strip. The addresses are stored locally with Qt settings. Close any phone app that is connected to the controllers first. The stereo effect is enabled by default; its toggle and minimum brightness slider are in the same plugin panel.

## Protocol

The plugin writes 9-byte E1 frames over BLE using service `FFF0` / characteristic `FFF3`, with `FFE5` / `FFE9` as a fallback for related revisions. The regular color command is `7E 07 05 03 RR GG BB 10 EF`; the audio-reactive color command uses `20` in byte 7. See the [Lotus Lamp protocol notes](https://github.com/wporter82/lotus-lamp-python/blob/main/docs/PROTOCOL.md) and the [OpenRGB plugin API](https://github.com/CalcProgrammer1/OpenRGB/blob/master/OpenRGBPluginInterface.h).

## License

MIT; see [LICENSE](LICENSE).
