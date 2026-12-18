#include "audio_bands.h"

#include <complex>

namespace gled {

void BandPass::configure(float rate, float low_hz, float high_hz) {
    using Complex = std::complex<float>;
    constexpr float pi = 3.14159265358979323846f;
    constexpr float inv_sqrt_two = 0.7071067811865475244f;
    // Prewarp the two cutoffs, transform the prototype pole into two
    // band-pass poles, then map each conjugate pair through the bilinear transform.
    const float low = tanf(pi * low_hz / rate);
    const float high = tanf(pi * high_hz / rate);
    const float center_sq = low * high;
    const Complex p = (high - low) * Complex(-inv_sqrt_two, inv_sqrt_two);
    const Complex root = std::sqrt(p * p - 4.0f * center_sq);
    const Complex a = p + root, b = p - root;
    // Choose the larger root before finding the other via their product, to
    // avoid subtractive cancellation on very wide bands.
    const Complex first = 0.5f * (std::norm(a) >= std::norm(b) ? a : b);
    const Complex poles[] = {first, center_sq / first};
    const float center = 2.0f * atanf(sqrtf(center_sq));
    const Complex z_inv(cosf(center), -sinf(center));
    const float numerator = std::abs((1.0f - z_inv) * (1.0f + z_inv));
    for (std::size_t i = 0; i < stages_.size(); ++i) {
        const Complex pole = (1.0f + poles[i]) / (1.0f - poles[i]);
        // Each stage has zeros at +/-1 and unity gain at the band center.
        const float gain = std::abs((1.0f - pole * z_inv) * (1.0f - std::conj(pole) * z_inv)) / numerator;
        stages_[i] = {gain, -2.0f * pole.real(), std::norm(pole), 0.0f, 0.0f};
    }
}

void BandPass::reset() {
    for (auto& stage : stages_)
        stage.z1 = stage.z2 = 0.0f;
}

}
