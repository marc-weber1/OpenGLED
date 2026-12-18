"""Validate the build-time YAML and emit the firmware's typed configuration."""
import argparse
import math
from pathlib import Path
import sys

try:
    import yaml
except ImportError:
    sys.exit("PyYAML is required: install it with python -m pip install PyYAML")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def section(config, name, keys, optional=False):
    value = config.get(name, {} if optional else None)
    require(isinstance(value, dict), f"{name} must be a mapping")
    for key in value:
        require(key in keys, f"Unknown {name} setting: {key}")
    return value


def number(value, name, low, high, *, integer=False):
    types = (int,) if integer else (int, float)
    require(type(value) in types and low <= value <= high and math.isfinite(value),
            f"{name} must be {'an integer' if integer else 'a number'} in [{low}, {high}]")
    return value


def f(value):
    return repr(float(value)) + "f"


def configure(path):
    doc = yaml.safe_load(path.read_text(encoding="utf-8"))
    require(isinstance(doc, dict), "YAML root must be a mapping")
    for key in doc:
        require(key in ("LED_SETTINGS", "AUDIO_SETTINGS", "ROTARY_ENCODER", "SHADER_FOLDER"),
                f"Unknown setting: {key}")
    led = section(doc, "LED_SETTINGS", {
        "GPIO_PIN", "WIDTH", "HEIGHT", "BRIGHTNESS", "GAMMA_CORRECTION", "COLOR_ORDER", "FRAME_RATE"})
    audio = section(doc, "AUDIO_SETTINGS", {
        "MICROPHONE", "I2S_SCK_PIN", "I2S_WS_PIN", "I2S_SD_PIN", "I2S_SLOT", "CHANNELS",
        "FREQUENCY_BANDS", "BAND_CUTOFF_FREQUENCIES", "SAMPLE_RATE", "SAMPLES_PER_PIXEL",
        "PIXELS_PER_BAND", "GAIN"})
    encoder = section(doc, "ROTARY_ENCODER", {"PIN_CLK", "PIN_DT"}, optional=True)

    def integer(group, key, default, low, high):
        return number(group.get(key, default), key, low, high, integer=True)

    def pin(group, key, default):
        value = integer(group, key, default, 0, 28)
        require(value <= 22 or value >= 26, f"{key}: GP{value} isn't on the Pico 2 headers")
        return value

    gpio = pin(led, "GPIO_PIN", 10)
    width = integer(led, "WIDTH", 144, 1, 144)
    height = integer(led, "HEIGHT", 1, 1, 144)
    require(width * height <= 144, "WIDTH * HEIGHT cannot exceed 144 LEDs")
    brightness = integer(led, "BRIGHTNESS", 32, 0, 255)
    gamma = number(led.get("GAMMA_CORRECTION", 1.0), "GAMMA_CORRECTION", 0.1, 5.0)
    order = led.get("COLOR_ORDER", "GRB")
    require(isinstance(order, str) and sorted(order) == ["B", "G", "R"],
            "COLOR_ORDER must be a permutation of RGB")
    fps = integer(led, "FRAME_RATE", 60, 1, 144)

    mic = audio.get("MICROPHONE", "T5848")
    require(mic in ("T5848", "INMP441", "NONE"), "MICROPHONE must be T5848, INMP441, or NONE")
    slot = audio.get("I2S_SLOT", "LEFT")
    require(slot in ("LEFT", "RIGHT"), "I2S_SLOT must be LEFT or RIGHT")
    sck = pin(audio, "I2S_SCK_PIN", 18)
    ws = pin(audio, "I2S_WS_PIN", 19)
    sd = pin(audio, "I2S_SD_PIN", 20)
    require(ws == sck + 1, "I2S_WS_PIN must be I2S_SCK_PIN + 1")
    integer(audio, "CHANNELS", 1, 1, 1)
    low_rate = 32000 if mic == "T5848" else 8000
    high_rate = 56000 if mic == "T5848" else 48000
    rate = integer(audio, "SAMPLE_RATE", 44100, low_rate, high_rate)
    samples = integer(audio, "SAMPLES_PER_PIXEL", 1024, 64, 8192)
    columns = integer(audio, "PIXELS_PER_BAND", 144, 1, 512)
    bands = integer(audio, "FREQUENCY_BANDS", 4, 1, 8)
    cutoffs = audio.get("BAND_CUTOFF_FREQUENCIES", [20, 250, 1000, 4000, 20000])
    require(isinstance(cutoffs, list) and len(cutoffs) == bands + 1,
            "BAND_CUTOFF_FREQUENCIES must have FREQUENCY_BANDS + 1 entries")
    for cutoff in cutoffs:
        # Leave margin for the rounded PIO clock divider and the float filter design.
        number(cutoff, "band cutoff", 10, 0.499 * rate)
    require(all(b - a >= 5 for a, b in zip(cutoffs, cutoffs[1:])),
            "Band cutoffs must increase by at least 5 Hz")
    gain = number(audio.get("GAIN", 50.0), "GAIN", 0.0, 10000.0)

    require(not encoder or len(encoder) == 2, "ROTARY_ENCODER needs both PIN_CLK and PIN_DT")
    clk = pin(encoder, "PIN_CLK", 16) if encoder else -1
    dt = pin(encoder, "PIN_DT", 17) if encoder else -1
    pins = [gpio] + ([sck, ws, sd] if mic != "NONE" else []) + ([clk, dt] if encoder else [])
    require(len(pins) == len(set(pins)), "LED, microphone, and encoder GPIOs must be distinct")

    shader_dir = doc.get("SHADER_FOLDER", "shaders")
    require(isinstance(shader_dir, str) and shader_dir, "SHADER_FOLDER must be a path")
    shader_dir = (path.parent / shader_dir).resolve()
    require(shader_dir.is_dir(), f"Shader folder does not exist: {shader_dir}")

    # Use conservative settling times. INMP441 startup is specified in SCK cycles.
    sck_hz = rate * 64
    warmup_us = 10000 if mic == "T5848" else ((1 << 18) * 1000000 + sck_hz - 1) // sck_hz + 20000
    header = f"""// Generated from YAML by configure.py; do not edit.
#pragma once
namespace config {{
inline constexpr int led_pin = {gpio}, width = {width}, height = {height}, fps = {fps};
inline constexpr int brightness = {brightness};
inline constexpr float gamma = {f(gamma)};
inline constexpr char color_order[] = \"{order}\";
inline constexpr char microphone[] = \"{mic}\";
inline constexpr bool capture_audio = {str(mic != 'NONE').lower()};
inline constexpr int sck_pin = {sck}, ws_pin = {ws}, sd_pin = {sd}, slot = {int(slot == 'RIGHT')};
inline constexpr int sample_rate = {rate}, warmup_us = {warmup_us};
inline constexpr int bands = {bands}, samples_per_pixel = {samples}, pixels_per_band = {columns};
inline constexpr float cutoffs[] = {{ {', '.join(map(f, cutoffs))} }};
inline constexpr float audio_gain = {f(gain)};
inline constexpr int encoder_clk = {clk}, encoder_dt = {dt};
}}
"""
    return shader_dir, header


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("yaml", type=Path)
    parser.add_argument("header", type=Path)
    args = parser.parse_args()
    try:
        shader_dir, header = configure(args.yaml.resolve())
        if not args.header.exists() or args.header.read_text(encoding="utf-8") != header:
            args.header.write_text(header, encoding="utf-8")
        print(shader_dir.as_posix())
    except (OSError, ValueError, yaml.YAMLError) as error:
        sys.exit(f"{args.yaml}: {error}")


if __name__ == "__main__":
    main()
