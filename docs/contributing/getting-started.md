# Build BoBoOS firmware

Use Git and Python in a virtual environment. From the root of your BoBoOS firmware checkout:

```sh
git submodule update --init --recursive
python -m pip install 'pioarduino==6.1.19' -r requirements.txt
```

`freeink-sdk` comes from the sibling repository `../freeink-sdk.git`. A fork or local mirror must resolve that URL to a repository containing the recorded commit. `git submodule status --recursive` should show no `-` (uninitialized) or `+` (wrong revision). If the commit is unavailable, ask the BoBoOS maintainers for the matching SDK. Do not substitute the tip of another SDK repository.

| Public CI target | Chip | Framework |
| --- | --- | --- |
| `metalio_eink4` (3.97-inch E-Ink 4) | ESP32-S3 | Arduino, prebuilt core |
| `metalio_eink4plus` (4.7-inch E-Ink 4 Plus) | ESP32-S31 | Arduino as an ESP-IDF component |

Select the environment explicitly. Use separate PlatformIO core directories: the two platform generations install incompatible packages under the same names. In a POSIX shell:

```sh
PLATFORMIO_CORE_DIR="$HOME/.platformio-s3" pio run -e metalio_eink4
PLATFORMIO_CORE_DIR="$HOME/.platformio-s31" pio run -e metalio_eink4plus
```

In PowerShell, set `$env:PLATFORMIO_CORE_DIR = "$HOME/.platformio-s3"` before the S3 command, and set it to `"$HOME/.platformio-s31"` before the Plus command. First builds download dependencies and the Plus builds ESP-IDF from source. Firmware is written to `.pio/build/<environment>/firmware.bin`. Neither command connects to a device. Never interchange the two images.

See [CONTRIBUTING](../../CONTRIBUTING.md) for local checks and the [architecture overview](architecture.md) for the source layout.
