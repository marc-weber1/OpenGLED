#pragma once

#include <array>
#include <cstdint>

namespace gled {

// Mono selection from 24-bit standard I2S in 32-bit L/R slots. One capture
// instance owns DMA IRQ 1. SCK and WS must be consecutive; SD can be separate.
class I2sInput {
public:
    static constexpr unsigned block_frames = 128;
    using Block = std::array<float, block_frames>;
    enum class Read { empty, samples, overrun };

    // Start continuous DMA and return the actual sample rate from the PIO divider.
    float start(unsigned sck, unsigned ws, unsigned sd, unsigned slot, unsigned sample_rate);
    Read read(Block& output);

private:
    static constexpr unsigned ring_blocks = 16, words_per_frame = 2;
    static constexpr unsigned block_words = block_frames * words_per_frame;
    static constexpr unsigned ring_bytes = ring_blocks * block_words * sizeof(uint32_t);
    static volatile uint32_t ring_[ring_blocks][block_words];
    volatile uint32_t completed_ = 0;
    uint32_t consumed_ = 0;
    unsigned slot_ = 0;
    unsigned dma_ = 0;

    static I2sInput* active_;
    static void dma_irq();
};

// Ignore the eight padding bits, including the bus's high-impedance tail.
inline float i2s_sample(uint32_t word) {
    int32_t signed_sample = static_cast<int32_t>(word >> 8);
    if (signed_sample >= (1 << 23)) signed_sample -= 1 << 24;
    return static_cast<float>(signed_sample) * (1.0f / 8388608.0f);
}

}
