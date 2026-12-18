#include "i2s_input.h"
#include "i2s_rx.pio.h"

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"

namespace gled {

I2sInput* I2sInput::active_ = nullptr;
alignas(I2sInput::ring_bytes) volatile uint32_t I2sInput::ring_[ring_blocks][block_words];

float I2sInput::start(unsigned sck, unsigned ws, unsigned sd, unsigned slot, unsigned sample_rate) {
    hard_assert(active_ == nullptr && ws == sck + 1 && slot < words_per_frame && sample_rate > 0);
    active_ = this;
    slot_ = slot;

    PIO pio = pio1;
    const unsigned sm = pio_claim_unused_sm(pio, true);
    const unsigned offset = pio_add_program(pio, &gled_i2s_rx_program);
    auto pio_config = gled_i2s_rx_program_get_default_config(offset);
    sm_config_set_sideset_pins(&pio_config, sck);
    sm_config_set_in_pins(&pio_config, sd);
    sm_config_set_in_shift(&pio_config, false, true, 32);
    sm_config_set_fifo_join(&pio_config, PIO_FIFO_JOIN_RX);
    const unsigned sys_hz = clock_get_hz(clk_sys);
    const unsigned ticks = sample_rate * 128;
    const unsigned divider = (sys_hz * uint64_t{256} + ticks / 2) / ticks;
    sm_config_set_clkdiv_int_frac8(&pio_config, divider >> 8, divider & 0xff);
    pio_gpio_init(pio, sck);
    pio_gpio_init(pio, ws);
    pio_gpio_init(pio, sd);
    gpio_pull_down(sd);
    pio_sm_init(pio, sm, offset + gled_i2s_rx_offset_start, &pio_config);
    pio_sm_set_consecutive_pindirs(pio, sm, sck, 2, true);
    pio_sm_set_consecutive_pindirs(pio, sm, sd, 1, false);
    pio_sm_exec(pio, sm, pio_encode_nop() | pio_encode_sideset(2, 0b10)); // WS high, SCK low

    dma_ = dma_claim_unused_channel(true);
    auto dma_config = dma_channel_get_default_config(dma_);
    channel_config_set_transfer_data_size(&dma_config, DMA_SIZE_32);
    channel_config_set_read_increment(&dma_config, false);
    channel_config_set_write_increment(&dma_config, true);
    channel_config_set_dreq(&dma_config, pio_get_dreq(pio, sm, false));
    static_assert(ring_bytes == (1u << 14));
    channel_config_set_ring(&dma_config, true, 14);
    // RP2350 can re-trigger the same channel after every block, keeping the
    // PIO FIFO drained even while the CPU is rendering or handling USB.
    dma_channel_configure(dma_, &dma_config, ring_, &pio->rxf[sm],
                          dma_encode_transfer_count_with_self_trigger(block_words), false);
    dma_irqn_acknowledge_channel(1, dma_);
    irq_set_exclusive_handler(DMA_IRQ_1, dma_irq);
    irq_set_priority(DMA_IRQ_1, PICO_HIGHEST_IRQ_PRIORITY);
    dma_irqn_set_channel_enabled(1, dma_, true);
    irq_set_enabled(DMA_IRQ_1, true);
    dma_start_channel_mask(1u << dma_);
    pio_sm_set_enabled(pio, sm, true);
    return static_cast<float>(sys_hz) * 2.0f / static_cast<float>(divider);
}

void I2sInput::dma_irq() {
    dma_irqn_acknowledge_channel(1, active_->dma_);
    ++active_->completed_;
}

I2sInput::Read I2sInput::read(Block& output) {
    const uint32_t ready = completed_;
    if (ready == consumed_) return Read::empty;

    // Keep a guard block between the reader and an in-progress DMA overwrite.
    if (ready - consumed_ < ring_blocks - 1) {
        __dmb();
        const auto& raw = ring_[consumed_ % ring_blocks];
        for (unsigned frame = 0; frame < block_frames; ++frame)
            output[frame] = i2s_sample(raw[frame * words_per_frame + slot_]);
        __dmb();
        if (completed_ - consumed_ < ring_blocks - 1) {
            ++consumed_;
            return Read::samples;
        }
    }

    consumed_ = completed_ - 1;
    return Read::overrun;
}

}
