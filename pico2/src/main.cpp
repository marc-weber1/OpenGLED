#include "audio_bands.h"
#include "config.h"
#include "effects.h"
#include "i2s_input.h"
#include "ws2812.pio.h"

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
constexpr unsigned led_count = config::width * config::height;
constexpr uint64_t frame_period_us = 1000000 / config::fps;
constexpr float inv_width = 1.0f / config::width, inv_height = 1.0f / config::height;
using Analyzer = gled::AudioBands<config::bands, config::pixels_per_band>;

class Strip {
public:
    void init() {
        const unsigned offset = pio_add_program(pio0, &gled_ws2812_program);
        const unsigned sm = pio_claim_unused_sm(pio0, true);
        auto pio_config = gled_ws2812_program_get_default_config(offset);
        sm_config_set_sideset_pins(&pio_config, config::led_pin);
        sm_config_set_out_shift(&pio_config, false, true, 24);
        sm_config_set_fifo_join(&pio_config, PIO_FIFO_JOIN_TX);
        sm_config_set_clkdiv(&pio_config, static_cast<float>(clock_get_hz(clk_sys)) / 8000000.0f);
        pio_gpio_init(pio0, config::led_pin);
        pio_sm_init(pio0, sm, offset, &pio_config);
        pio_sm_set_consecutive_pindirs(pio0, sm, config::led_pin, 1, true);
        pio_sm_set_enabled(pio0, sm, true);

        dma_ = dma_claim_unused_channel(true);
        auto dma_config = dma_channel_get_default_config(dma_);
        channel_config_set_transfer_data_size(&dma_config, DMA_SIZE_32);
        channel_config_set_read_increment(&dma_config, true);
        channel_config_set_write_increment(&dma_config, false);
        channel_config_set_dreq(&dma_config, pio_get_dreq(pio0, sm, true));
        dma_channel_configure(dma_, &dma_config, &pio0->txf[sm], pixels_.data(),
                              dma_encode_transfer_count(led_count), false);

        for (unsigned i = 0; i < levels_.size(); ++i) {
            const float scaled = config::brightness * powf(static_cast<float>(i) / 255.0f, config::gamma);
            levels_[i] = static_cast<uint8_t>(scaled + 0.5f);
        }
    }

    bool ready() const { return !dma_channel_is_busy(dma_) && time_us_64() >= next_tx_; }

    void set(unsigned i, float red, float green, float blue) {
        // Slang colors stay in logical RGB. Wire order is a strip setting.
        const uint32_t rgb[] = {level(red), level(green), level(blue)};
        uint32_t word = 0;
        for (unsigned byte = 0; byte < 3; ++byte) {
            const char color = config::color_order[byte];
            word = (word << 8) | rgb[color == 'R' ? 0 : color == 'G' ? 1 : 2];
        }
        pixels_[i] = word << 8;
    }

    // Caller must not write pixels_ until the next ready(). The extra delay
    // accounts for the WS2812 reset latch after all words leave the FIFO.
    void show() {
        __dmb(); // Publish all pixel writes before the DMA starts reading.
        dma_channel_set_read_addr(dma_, pixels_.data(), true);
        next_tx_ = time_us_64() + led_count * 30 + 350;
    }

    void sweep() {
        const float center = (led_count - 1) * 0.5f;
        const auto falloff = [](float d) { return std::max(0.0f, 1.0f - d / 12.0f); };
        for (unsigned head = 0; head < led_count + 12; head += 2) {
            while (!ready()) sleep_us(100);
            const float pos = static_cast<float>(head);
            for (unsigned i = 0; i < led_count; ++i) {
                const float x = static_cast<float>(i);
                set(i, falloff(fabsf(pos - (led_count - 1 - x))),
                    falloff(fabsf(pos - x)), falloff(fabsf(fabsf(x - center) - pos * 0.5f)));
            }
            show();
            sleep_ms(8);
        }
        while (!ready()) sleep_us(100);
        pixels_.fill(0);
        show();
    }

private:
    uint8_t level(float value) const {
        // Negative cyan lobes and invalid values map to black.
        return value > 0.0f ? levels_[static_cast<unsigned>(std::min(value, 1.0f) * 255.0f + 0.5f)] : 0;
    }

    uint64_t next_tx_ = 0;
    unsigned dma_ = 0;
    std::array<uint32_t, led_count> pixels_{};
    std::array<uint8_t, 256> levels_{};
};

class Encoder {
public:
    void init() {
        if constexpr (config::encoder_clk >= 0) {
            for (int pin : {config::encoder_clk, config::encoder_dt}) {
                gpio_init(pin);
                gpio_pull_up(pin);
            }
            previous_ = state();
        }
    }
    int poll() {
        if constexpr (config::encoder_clk >= 0) {
            static constexpr int8_t transitions[] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
            const unsigned next = state();
            if ((next ^ previous_) == 3) steps_ = 0;
            steps_ += transitions[previous_ * 4 + next];
            previous_ = next;
            if (steps_ >= 4 || steps_ <= -4) {
                const int delta = steps_ > 0 ? 1 : -1;
                steps_ = 0;
                return delta;
            }
        }
        return 0;
    }

private:
    static unsigned state() {
        return (static_cast<unsigned>(gpio_get(config::encoder_clk)) << 1) | gpio_get(config::encoder_dt);
    }
    unsigned previous_ = 0;
    int steps_ = 0;
};

Strip strip;
Encoder encoder;
gled::I2sInput mic; // DMA ring needs static, aligned storage rather than stack space.

void render(const Effect& effect, Analyzer& audio, float time) {
    for (unsigned i = 0; i < led_count; ++i) {
        const float u = (static_cast<float>(i % config::width) + 0.5f) * inv_width;
        const float v = (static_cast<float>(i / config::width) + 0.5f) * inv_height;
        float r, g, b;
        effect.shade(u, v, time, audio.history.samples.data(), config::pixels_per_band,
                     config::bands, audio.history.oldest, &r, &g, &b);
        strip.set(i, r, g, b);
    }
    strip.show();
}

}

int main() {
    stdio_init_all();
    strip.init();
    strip.sweep();
    encoder.init();

    const float rate = config::capture_audio
        ? mic.start(config::sck_pin, config::ws_pin, config::sd_pin, config::slot, config::sample_rate)
        : static_cast<float>(config::sample_rate);
    const uint64_t start = time_us_64();
    const uint64_t settled = start + config::warmup_us;
    // Analyzer state/history can exceed the default Pico stack at larger configs.
    static Analyzer audio(rate, config::cutoffs, config::samples_per_pixel, config::audio_gain);
    auto next_frame = start;
    auto next_diag = start + 1000000;
    auto next_demo = start;
    uint32_t overruns = 0;
    float peak = 0.0f;
    int effect_index = 0;
    constexpr int effect_count = static_cast<int>(std::size(effects));
    gled::I2sInput::Block block;

    while (true) {
        const int delta = encoder.poll();
        if (delta && effect_count > 1) {
            effect_index = (effect_index + delta + effect_count) % effect_count;
            printf("Effect: %s\n", effects[effect_index].name);
        }

        // Limit work per pass so that an audio backlog cannot starve the LEDs.
        if constexpr (config::capture_audio) {
            for (int i = 0; i < 4; ++i) {
                const auto status = mic.read(block);
                if (status == gled::I2sInput::Read::empty) break;
                if (status == gled::I2sInput::Read::overrun) {
                    ++overruns;
                    audio.reset_window();
                    continue;
                }
                if (time_us_64() < settled + 1000000ull * block.size() / config::sample_rate) continue;
                for (const float sample : block) {
                    peak = std::max(peak, fabsf(sample));
                    audio.push(sample);
                }
            }
        }

        const uint64_t now = time_us_64();
        const float time = static_cast<float>(now - start) * 1.0e-6f;
        if constexpr (!config::capture_audio) {
            if (now >= next_demo) {
                std::array<float, config::bands> levels;
                for (unsigned band = 0; band < levels.size(); ++band)
                    levels[band] = 0.45f + 0.4f * sinf(time * (3.0f + static_cast<float>(band)));
                audio.history.push(levels);
                next_demo = now + 1000000ull * config::samples_per_pixel / config::sample_rate;
            }
        }
        if (now >= next_frame && strip.ready()) {
            render(effects[effect_index], audio, time);
            next_frame = now + frame_period_us;
        }
        if (now >= next_diag) {
            printf("%s | %s | %lu Hz | peak %u/1000 | DMA overruns %lu\n", effects[effect_index].name,
                   config::microphone, static_cast<unsigned long>(rate + 0.5f),
                   static_cast<unsigned>(peak * 1000.0f), static_cast<unsigned long>(overruns));
            peak = 0.0f;
            next_diag = now + 1000000;
        }
        sleep_us(300);
    }
}
