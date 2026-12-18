# OpenGLED for Raspberry Pi Pico 2

Standalone firmware for the **Arm Cortex-M33** Pico 2. It renders up to 144 WS2812-compatible RGB LEDs, analyzes mono I²S audio, and can cycle compiled effects with a KY-040 encoder. The existing Linux/GLES application remains in `SBC/`.

## Build and flash

Use CMake (3.20+), Ninja, an Arm GNU toolchain (`arm-none-eabi-g++`), a native C/C++ toolchain for Pico SDK host tools, and Python 3 with PyYAML. On Windows, run the build from a developer shell or the Raspberry Pi Pico VS Code extension environment with CMake, Ninja, and the Arm toolchain on `PATH`.

From the repository root:

```sh
python -m pip install PyYAML
# Needed for USB serial diagnostics if your Pico SDK clone has empty submodules:
git -C external/pico-sdk submodule update --init lib/tinyusb
cmake -S pico2 -B pico2/build/pico -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build pico2/build/pico
```

The build defaults to `external/pico-sdk` and finds `slangc` in `external/slang-*/bin` or on `PATH`. Override these with `-DPICO_SDK_PATH=...` and `-DSLANGC=...` if needed. `slangc` must be a **host** executable: use the Windows package when building on Windows, or a Linux package when building in Linux/WSL. The first firmware build may also fetch the SDK's matching `picotool` to generate the UF2.

Hold **BOOTSEL** while connecting the Pico and copy [`build/pico/opengled_pico2.uf2`](build/pico/opengled_pico2.uf2) to its USB drive. On boot it runs a red/green/blue sweep before starting the effect. The USB serial port (if TinyUSB was available during the build) reports the selected effect, mic profile, sample rate, raw audio peak, and DMA overruns once per second.

## YAML and wiring

Edit [`example-config.yaml`](example-config.yaml), or configure with `-DOPENGLED_CONFIG=/absolute/path/to/config.yaml`. The file keeps the SBC's `LED_SETTINGS`, `AUDIO_SETTINGS`, `ROTARY_ENCODER`, and `SHADER_FOLDER` layout. Settings and shaders are compiled into the UF2: **rebuild and reflash after changes**, with no SD card or YAML parser on the Pico. Paths in `SHADER_FOLDER` are relative to the selected YAML file.

| Signal | Default Pico GPIO | Notes |
|---|---:|---|
| LED DIN | GP10 | Connect via an appropriate 3.3 V-to-5 V logic buffer for a 5 V strip. Power the strip from a suitable separate supply and share ground with the Pico. |
| Mic SCK/BCLK | GP18 | Pico is the I²S clock master. |
| Mic WS/LRCLK | GP19 | Must immediately follow SCK (`SCK + 1`). |
| Mic SD/DOUT | GP20 | Can be moved to another free GPIO. |
| Encoder CLK/DT | GP16/GP17 | Optional: uncomment `ROTARY_ENCODER`. Use 3.3 V and common ground. |

To switch microphones, set `AUDIO_SETTINGS.MICROPHONE` to `T5848` or `INMP441`, choose `I2S_SLOT: LEFT` or `RIGHT` to match the mic’s L/R pin, and set the pins if your wiring differs. Both profiles use the same PIO/DMA input library: 24-bit standard I²S in 32-bit L/R slots with a 64× bit clock. The profiles select settling time and allowable sample rates. `44100` and `48000` are supported by both. The T5848 profile runs in High Quality mode, not AAD or Low Power mode.

- **INMP441:** A typical breakout runs at 3.3 V. L/R low selects LEFT and high selects RIGHT.
- **T5848:** The bare mic requires **1.8 V power and level translation** (SCK/WS down, SD up), as in the repo schematic. Do not connect a bare T5848 directly to Pico 3.3 V GPIO or supply. If using a module, check its own pinout and voltage ratings. Tie L/R to the appropriate rail on the mic side.
- Follow the mic/module datasheet for an SD pull-down if needed; SD is high impedance during the unused part of the frame.

For a test without a microphone, set `MICROPHONE: NONE`; the startup sweep is followed by `wavey` driven with synthetic band levels. If the sweep shows the wrong colors, adjust `LED_SETTINGS.COLOR_ORDER` to match the strip's wire order. Use `GAMMA_CORRECTION: 1.0` to match the SBC's currently inactive gamma correction.

## Slang effects and DSP

At build time `slangc -target cpp -whole-program` generates C++ that the Arm toolchain compiles with the Slang headers. Only the generated native code runs on the Pico; there is no shader compiler, OpenGL driver, or texture API in the firmware.

`wavey.slang` preserves the original LED-center coordinates, bass lookup, and cyan sine wave. `audio.slangh` samples a floating-point band history with normalized coordinates, bilinear interpolation, and repeat wrapping. The CPU clamps colors before turning them into LED bytes. The Pico uses two float Butterworth biquads per band, float RMS with configurable gain, and a ring that is initially zero-filled (new levels appear on the right). Unlike the SBC texture path it does not quantize or wrap band levels to 8 bits before rendering.

To add an effect, put `name.slang` in `SHADER_FOLDER` with a `gled_name` exported function matching the signature in `wavey.slang`. The build discovers and sorts the effects by filename; the optional encoder cycles this list. Only `wavey` is included here, so the encoder will not change effects until you add a second one.

## Host tests

Use a native C++ compiler and the stock YAML, without Pico hardware:

```sh
cmake -S pico2 -B pico2/build/host -G Ninja -DOPENGLED_HOST_TESTS=ON
cmake --build pico2/build/host
ctest --test-dir pico2/build/host --output-on-failure
```

The tests check I²S word decoding, float filter response and history, a 144-pixel reference frame against the generated Slang effect, and configuration for both microphones. On hardware, verify the sweep first, then tap/speak near the mic and check that the peak changes and the overrun count stays at zero.
