// Reverses the game's live audio output during a rewind at the copy of each channel to Windows' spatial audio.
// Records a rolling 16-second PCM ring buffer on the audio render thread and plays it backwards while rewinding.
#pragma once
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <vector>

namespace audio {

constexpr int kMaxStreams = 4;
// Which of the known streams this is, a new one taking the next free place; -1: no place left.
int streamSlot(std::atomic<void*> (&known)[kMaxStreams], void* stream);

// Pure PCM ring buffer exposed for offline unit testing (audio_test.cpp).
class RingBuffer {
public:
    void init(uint32_t sampleRate, uint32_t channels, double seconds = 16.0);
    void clear();
    void pushFloat(const float* samples, uint32_t frames);
    void startRewind();
    // Pulls up to FRAMES reversed frames into OUT (zero-fills once the recorded history runs out).
    // Returns how many non-silent history frames were produced.
    uint32_t pullReversedFloat(float* out, uint32_t frames);
    void stopRewind();

    bool ready() const { return rate_ != 0; }
    uint32_t sampleRate() const { return rate_; }
    uint32_t channels() const { return channels_; }
    double recordedSeconds() const { return rate_ ? static_cast<double>(avail_) / rate_ : 0.0; }
    uint32_t resumeFadeLeft() const { return resumeFade_; }
    void applyResumeFade(float* samples, uint32_t frames);

private:
    std::vector<float> data_;
    uint32_t rate_ = 0, channels_ = 0, capFrames_ = 0;
    uint64_t writePos_ = 0, readPos_ = 0;
    uint32_t avail_ = 0, rewindAvail_ = 0;
    uint32_t fadeInDone_ = 0, resumeFade_ = 0;
};

struct Stats {
    int sampleRate = 0, channels = 0, bitsPerSample = 0;
    double secondsRecorded = 0;
    int callbacks = 0, streams = 0;
};

bool install(HMODULE module);
void startRewind();
void stopRewind();
void clear();
Stats stats();

}  // namespace audio
