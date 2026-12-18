#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace gled {

// Two biquads: a 2nd-order Butterworth prototype transformed to a band-pass.
class BandPass {
public:
    void configure(float rate, float low_hz, float high_hz);
    void reset();
    float process(float sample) {
        for (auto& stage : stages_) {
            const float y = stage.b0 * sample + stage.z1;
            stage.z1 = stage.z2 - stage.a1 * y;
            stage.z2 = -stage.b0 * sample - stage.a2 * y;
            sample = y;
        }
        return sample;
    }

private:
    struct Stage { float b0{}, a1{}, a2{}, z1{}, z2{}; };
    std::array<Stage, 2> stages_{};
};

template <std::size_t Bands, std::size_t Columns>
struct AudioHistory {
    std::array<float, Bands * Columns> samples{};
    int oldest = 0;

    void push(const std::array<float, Bands>& levels) {
        for (std::size_t band = 0; band < Bands; ++band)
            samples[band * Columns + oldest] = levels[band];
        oldest = (oldest + 1) % static_cast<int>(Columns);
    }
};

template <std::size_t Bands, std::size_t Columns>
class AudioBands {
public:
    AudioBands(float rate, const float (&edges)[Bands + 1], unsigned samples_per_pixel, float gain)
        : window_(samples_per_pixel), gain_(gain) {
        for (std::size_t band = 0; band < Bands; ++band)
            filters_[band].configure(rate, edges[band], edges[band + 1]);
    }

    void push(float sample) {
        for (std::size_t band = 0; band < Bands; ++band) {
            const float value = filters_[band].process(sample);
            sum_sq_[band] += value * value;
        }
        if (++count_ == window_) {
            std::array<float, Bands> levels;
            for (std::size_t band = 0; band < Bands; ++band)
                levels[band] = std::min(1.0f, gain_ * sqrtf(sum_sq_[band] / static_cast<float>(window_)));
            history.push(levels);
            sum_sq_.fill(0.0f);
            count_ = 0;
        }
    }

    // Don't join samples across a DMA overrun into one window or filter state.
    void reset_window() {
        for (auto& filter : filters_)
            filter.reset();
        sum_sq_.fill(0.0f);
        count_ = 0;
    }

    AudioHistory<Bands, Columns> history;

private:
    std::array<BandPass, Bands> filters_;
    std::array<float, Bands> sum_sq_{};
    const unsigned window_;
    const float gain_;
    unsigned count_ = 0;
};

}
