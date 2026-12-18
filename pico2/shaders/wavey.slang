// Pico port of SBC/shaders/wavey.fs. x and y are normalized pixel centers.
#include "audio.slangh"

export __extern_cpp void gled_wavey(float x, float y, float time, float* history,
                                    int columns, int bands, int oldest,
                                    out float red, out float green, out float blue)
{
    red = sampleAudio(history, columns, bands, oldest, float2(lerp(0.75, 1.0, x), 0.125));
    float treble = sampleAudio(history, columns, bands, oldest, float2(0.99, 0.625));
    green = blue = sin((-0.4 * time + x) * 60.0) * treble;
}
