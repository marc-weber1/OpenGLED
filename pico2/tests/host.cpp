#include "audio_bands.h"
#include "effects.h"
#include "i2s_input.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

void near(float actual, float expected, float tolerance, const char* what) {
    if (!(fabsf(actual - expected) <= tolerance)) {
        fprintf(stderr, "%s: got %g, expected %g (+/- %g)\n", what,
                static_cast<double>(actual), static_cast<double>(expected), static_cast<double>(tolerance));
        std::exit(1);
    }
}

float band_gain(float low, float high, float tone) {
    constexpr float rate = 44100.0f;
    constexpr float two_pi = 6.283185307179586f;
    constexpr int n = 44100;
    gled::BandPass filter;
    filter.configure(rate, low, high);
    float power = 0.0f, in_power = 0.0f;
    for (int i = 0; i < 2 * n; ++i) {
        const float x = sinf(two_pi * tone * (static_cast<float>(i) / rate));
        const float y = filter.process(x);
        if (i >= n) {
            power += y * y;
            in_power += x * x;
        }
    }
    return sqrtf(power / in_power);
}

void test_audio() {
    near(gled::i2s_sample(0x7fffffab), 1.0f - 1.0f / 8388608.0f, 0.0f, "max PCM with padding");
    near(gled::i2s_sample(0x800000ff), -1.0f, 0.0f, "min PCM with padding");
    near(gled::i2s_sample(0xffffff00), -1.0f / 8388608.0f, 0.0f, "negative PCM");
    near(gled::i2s_sample(0xff), 0.0f, 0.0f, "ignore padding");
    near(band_gain(20.0f, 250.0f, 70.0f), 1.0f, 0.02f, "bass passband");
    near(band_gain(20.0f, 250.0f, 20.0f), 0.7071f, 0.025f, "bass lower cutoff");
    near(band_gain(20.0f, 250.0f, 250.0f), 0.7071f, 0.025f, "bass upper cutoff");
    near(band_gain(20.0f, 250.0f, 1000.0f), 0.0f, 0.06f, "reject higher octaves");
    near(band_gain(1000.0f, 4000.0f, 2000.0f), 1.0f, 0.02f, "treble passband");
    near(band_gain(1000.0f, 4000.0f, 50.0f), 0.0f, 0.01f, "reject low frequencies");

    constexpr float edges[] = {20.0f, 250.0f, 1000.0f, 4000.0f, 20000.0f};
    gled::AudioBands<4, 3> audio(44100.0f, edges, 1024, 50.0f);
    for (int i = 0; i < 1024 * 5 - 1; ++i)
        audio.push(sinf(6.28318530718f * 70.0f * static_cast<float>(i) / 44100.0f));
    near(static_cast<float>(audio.history.oldest), 1.0f, 0.0f, "window count and history wrap");
    near(audio.history.samples[0], 1.0f, 0.0f, "RMS saturates instead of overflowing");
    audio.reset_window();
    audio.push(0.0f);
    near(static_cast<float>(audio.history.oldest), 1.0f, 0.0f, "discard partial window after overrun");
}

void test_wavey() {
    const Effect* wavey = nullptr;
    for (const auto& effect : effects)
        if (std::strcmp(effect.name, "wavey") == 0) wavey = &effect;
    if (!wavey) std::abort();

    // Store the gradient in a rotated buffer to exercise the Slang ring sampler.
    constexpr int columns = 144, bands = 4, oldest = 81;
    std::array<float, columns * bands> history{};
    for (int i = 0; i < columns; ++i) {
        history[(i + oldest) % columns] = static_cast<float>(i) / (columns - 1);
        history[2 * columns + (i + oldest) % columns] = 0.8f;
    }
    constexpr float time = 2.75f;
    for (int i = 0; i < 144; ++i) {
        const float u = (static_cast<float>(i) + 0.5f) / 144.0f;
        const float texel = (0.75f + 0.25f * u) * columns - 0.5f;
        const float expected_r = texel < columns - 1 ? texel / (columns - 1) : columns - texel;
        const float expected_cyan = 0.8f * sinf((u - 0.4f * time) * 60.0f);
        float r, g, b;
        wavey->shade(u, 0.5f, time, history.data(), columns, bands, oldest, &r, &g, &b);
        near(r, expected_r, 0.00003f, "wavey bass sample (including GL_REPEAT at last LED)");
        near(g, expected_cyan, 0.00003f, "wavey green");
        near(b, expected_cyan, 0.00003f, "wavey blue");
    }
}

}

int main() {
    test_audio();
    test_wavey();
}
