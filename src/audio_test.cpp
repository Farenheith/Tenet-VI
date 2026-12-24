// Offline unit test for the audio reverse ring buffer (audio.cpp).
#include "audio.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#define CHECK(x) ((x) ? void() : (printf("FAILED line %d: %s\n", __LINE__, #x), exit(1)))

extern "C" uint32_t getGameVersion() { return 0; }
extern "C" void* getGameImage(size_t*) { return nullptr; }
extern "C" int hookInstall(HMODULE, void*, void*, void**, const void*, int) { return 0; }

int main() {
    audio::RingBuffer rb;
    rb.init(1000, 2, 1.0);  // 1000 frames capacity, stereo
    // Push 800 frames with distinct L/R ramps (L = frame index, R = -frame index).
    std::vector<float> in(800 * 2);
    for (int f = 0; f < 800; f++) {
        in[f * 2 + 0] = static_cast<float>(f);
        in[f * 2 + 1] = -static_cast<float>(f);
    }
    rb.pushFloat(in.data(), 800);
    CHECK(std::fabs(rb.recordedSeconds() - 0.8) < 0.001);

    // Rewind 500 frames: frame 799 -> 300 in reverse order (past the 256-frame fade-in, exact values match).
    rb.startRewind();
    std::vector<float> out(500 * 2, 0.0f);
    const uint32_t got = rb.pullReversedFloat(out.data(), 500);
    CHECK(got == 500);
    // First frame has fade-in gain 0; frame 300 of pull corresponds to original frame 499 (gain 1.0, well above tail fade).
    CHECK(std::fabs(out[0]) < 1e-4f);
    CHECK(std::fabs(out[300 * 2 + 0] - 499.0f) < 0.01f);
    CHECK(std::fabs(out[300 * 2 + 1] + 499.0f) < 0.01f);

    // Stop rewind: undone future (frames 300..799) must be discarded, leaving 300 frames recorded (0.3 s).
    rb.stopRewind();
    CHECK(std::fabs(rb.recordedSeconds() - 0.3) < 0.001);
    CHECK(rb.resumeFadeLeft() == 256);

    // Resume fade smoothly ramps 0 -> 1 over 256 frames.
    std::vector<float> live(300 * 2, 1.0f);
    rb.applyResumeFade(live.data(), 300);
    CHECK(live[0] < 0.01f && live[256 * 2] > 0.99f && rb.resumeFadeLeft() == 0);

    // Overflow past capacity (push 1500 frames into 1000-frame ring) wraps cleanly and keeps the newest 1000 frames.
    rb.clear();
    std::vector<float> big(1500 * 2);
    for (int f = 0; f < 1500; f++) big[f * 2] = static_cast<float>(f), big[f * 2 + 1] = 1.0f;
    rb.pushFloat(big.data(), 1500);
    CHECK(std::fabs(rb.recordedSeconds() - 1.0) < 0.001);
    rb.startRewind();
    std::vector<float> tail(400 * 2);
    CHECK(rb.pullReversedFloat(tail.data(), 400) == 400);
    // Frame 300 of pull = original frame 1499 - 300 = 1199.
    CHECK(std::fabs(tail[300 * 2] - 1199.0f) < 0.01f);

    // Two streams with the same channel numbers never share a place.
    std::atomic<void*> known[audio::kMaxStreams] = {};
    int s[audio::kMaxStreams + 1];
    CHECK(audio::streamSlot(known, &s[0]) == 0 && audio::streamSlot(known, &s[1]) == 1 && audio::streamSlot(known, &s[0]) == 0);
    CHECK(audio::streamSlot(known, &s[2]) == 2 && audio::streamSlot(known, &s[3]) == 3 && audio::streamSlot(known, &s[4]) == -1);

    puts("audio: ok");
    return 0;
}
