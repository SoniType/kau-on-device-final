#include "feature_extractor.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>

int main() {
    std::array<float, audio_hid::FeatureExtractor::kAudioSamples> silence{};
    std::array<std::uint8_t, audio_hid::FeatureExtractor::kTensorBytes> tensor{};

    audio_hid::FeatureExtractor extractor;
    extractor.process(silence.data(), tensor.data());

    for (std::size_t i = 0; i < tensor.size(); i += 3) {
        assert(tensor[i] == 0U);
        assert(tensor[i + 1] == 128U);
        assert(tensor[i + 2] == 128U);
    }

    std::cout << "test_feature_extractor: PASS\n";
    return 0;
}
