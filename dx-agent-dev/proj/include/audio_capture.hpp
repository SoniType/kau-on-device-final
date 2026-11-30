#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace audio_hid {

struct AudioCaptureConfig {
    std::string device = "hw:2,0";
    unsigned int source_rate = 48000;
    std::size_t period_frames = 480;
    bool prefer_mmap = true;
};

class AudioCapture {
public:
    explicit AudioCapture(const AudioCaptureConfig& config);
    ~AudioCapture();

    AudioCapture(const AudioCapture&) = delete;
    AudioCapture& operator=(const AudioCapture&) = delete;

    std::size_t read_16k(float* output, std::size_t capacity);
    bool using_mmap() const;
    bool consume_xrun();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

bool read_wav_16k(const std::string& path, std::vector<float>& samples);

}  // namespace audio_hid
