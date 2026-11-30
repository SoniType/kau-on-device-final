#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace audio_hid {

class FeatureExtractor {
public:
    static constexpr std::size_t kAudioSamples = 16000U;
    static constexpr std::size_t kTensorBytes = 64U * 64U * 3U;

    FeatureExtractor();
    ~FeatureExtractor();

    FeatureExtractor(const FeatureExtractor&) = delete;
    FeatureExtractor& operator=(const FeatureExtractor&) = delete;

    void process(const float* audio, std::uint8_t* output_hwc);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace audio_hid
