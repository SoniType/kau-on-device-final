#include "feature_extractor.hpp"

#include <fftw3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace audio_hid {
namespace {

constexpr int kSampleRate = 16000;
constexpr int kWindowSamples = 400;
constexpr int kFftSize = 512;
constexpr int kFrameHop = 250;
constexpr int kFrames = 64;
constexpr int kMels = 64;
constexpr int kBins = kFftSize / 2 + 1;
constexpr int kDelta = 4;
constexpr double kDbLow = -90.0;
constexpr double kDbHigh = 5.0;
constexpr double kDeltaOne = 6.0;
constexpr double kDeltaTwo = 1.5;

double hz_to_mel(double frequency) {
    constexpr double frequency_spacing = 200.0 / 3.0;
    constexpr double minimum_log_hz = 1000.0;
    const double log_step = std::log(6.4) / 27.0;
    if (frequency >= minimum_log_hz) {
        return minimum_log_hz / frequency_spacing +
               std::log(std::max(frequency, 1e-10) / minimum_log_hz) /
                   log_step;
    }
    return frequency / frequency_spacing;
}

double mel_to_hz(double mel) {
    constexpr double frequency_spacing = 200.0 / 3.0;
    constexpr double minimum_log_hz = 1000.0;
    const double log_step = std::log(6.4) / 27.0;
    const double minimum_log_mel = minimum_log_hz / frequency_spacing;
    if (mel >= minimum_log_mel) {
        return minimum_log_hz *
               std::exp(log_step * (mel - minimum_log_mel));
    }
    return frequency_spacing * mel;
}

struct Tables {
    std::array<double, kFftSize> window{};
    std::array<int, kMels> mel_begin{};
    std::array<int, kMels> mel_count{};
    std::array<int, kMels> mel_offset{};
    std::array<double, kMels * kBins> mel_weights{};

    Tables() {
        std::array<double, kMels + 2> edges{};
        const double mel_low = hz_to_mel(50.0);
        const double mel_high = hz_to_mel(8000.0);
        for (int i = 0; i < kMels + 2; ++i) {
            edges[static_cast<std::size_t>(i)] = mel_to_hz(
                mel_low + (mel_high - mel_low) * i / (kMels + 1));
        }
        std::array<double, kMels + 1> widths{};
        for (int i = 0; i < kMels + 1; ++i) {
            widths[static_cast<std::size_t>(i)] =
                edges[static_cast<std::size_t>(i + 1)] -
                edges[static_cast<std::size_t>(i)];
        }

        int filled = 0;
        for (int mel = 0; mel < kMels; ++mel) {
            const double normalization =
                2.0 / (edges[static_cast<std::size_t>(mel + 2)] -
                       edges[static_cast<std::size_t>(mel)]);
            int begin = -1;
            int end = -1;
            std::array<double, kBins> row{};
            for (int bin = 0; bin < kBins; ++bin) {
                const double hz =
                    (kSampleRate / 2.0) * bin / (kBins - 1);
                const double rise =
                    -(edges[static_cast<std::size_t>(mel)] - hz) /
                    widths[static_cast<std::size_t>(mel)];
                const double fall =
                    (edges[static_cast<std::size_t>(mel + 2)] - hz) /
                    widths[static_cast<std::size_t>(mel + 1)];
                const double weight = std::max(0.0, std::min(rise, fall)) *
                                      normalization;
                row[static_cast<std::size_t>(bin)] = weight;
                if (weight != 0.0) {
                    if (begin < 0) {
                        begin = bin;
                    }
                    end = bin + 1;
                }
            }
            if (begin < 0) {
                begin = 0;
                end = 0;
            }
            mel_begin[static_cast<std::size_t>(mel)] = begin;
            mel_count[static_cast<std::size_t>(mel)] = end - begin;
            mel_offset[static_cast<std::size_t>(mel)] = filled;
            for (int bin = begin; bin < end; ++bin) {
                mel_weights[static_cast<std::size_t>(filled++)] =
                    row[static_cast<std::size_t>(bin)];
            }
        }

        const int pad = (kFftSize - kWindowSamples) / 2;
        const double pi = std::acos(-1.0);
        for (int sample = 0; sample < kWindowSamples; ++sample) {
            window[static_cast<std::size_t>(pad + sample)] =
                0.5 - 0.5 *
                          std::cos(
                              2.0 * pi * sample / kWindowSamples);
        }
    }
};

const Tables& tables() {
    static const Tables value;
    return value;
}

std::uint8_t quantize(double value, double low, double high) {
    const double normalized =
        std::max(0.0, std::min(1.0, (value - low) / (high - low)));
    return static_cast<std::uint8_t>(std::llround(normalized * 255.0));
}

std::size_t matrix_index(int mel, int frame) {
    return static_cast<std::size_t>(mel * kFrames + frame);
}

void delta(
    const std::array<double, kMels * kFrames>& input,
    std::array<double, kMels * kFrames>& output) {
    constexpr double denominator = 2.0 * (1.0 + 4.0 + 9.0 + 16.0);
    for (int mel = 0; mel < kMels; ++mel) {
        std::array<double, kFrames + 2 * kDelta> padded{};
        for (int frame = 0; frame < kFrames; ++frame) {
            padded[static_cast<std::size_t>(kDelta + frame)] =
                input[matrix_index(mel, frame)];
        }
        for (int at = 0; at < kDelta; ++at) {
            padded[static_cast<std::size_t>(at)] =
                input[matrix_index(mel, 0)];
            padded[static_cast<std::size_t>(kDelta + kFrames + at)] =
                input[matrix_index(mel, kFrames - 1)];
        }
        for (int frame = 0; frame < kFrames; ++frame) {
            double accumulator = 0.0;
            for (int offset = 1; offset <= kDelta; ++offset) {
                accumulator += offset *
                    (padded[static_cast<std::size_t>(
                         kDelta + frame + offset)] -
                     padded[static_cast<std::size_t>(
                         kDelta + frame - offset)]);
            }
            output[matrix_index(mel, frame)] =
                accumulator / denominator;
        }
    }
}

}  // namespace

struct FeatureExtractor::Impl {
    double* fft_input = nullptr;
    fftw_complex* fft_output = nullptr;
    fftw_plan fft_plan = nullptr;
    std::array<double, FeatureExtractor::kAudioSamples + kFftSize> padded{};
    std::array<double, kBins> power{};
    std::array<double, kMels * kFrames> log_mel{};
    std::array<double, kMels * kFrames> delta_one{};
    std::array<double, kMels * kFrames> delta_two{};

    Impl() {
        fft_input =
            static_cast<double*>(fftw_malloc(sizeof(double) * kFftSize));
        fft_output = static_cast<fftw_complex*>(
            fftw_malloc(sizeof(fftw_complex) * kBins));
        if (fft_input == nullptr || fft_output == nullptr) {
            throw std::runtime_error("failed to allocate FFTW workspace");
        }
        fft_plan = fftw_plan_dft_r2c_1d(
            kFftSize, fft_input, fft_output, FFTW_ESTIMATE);
        if (fft_plan == nullptr) {
            throw std::runtime_error("failed to create FFTW plan");
        }
        (void)tables();
    }

    ~Impl() {
        if (fft_plan != nullptr) {
            fftw_destroy_plan(fft_plan);
        }
        fftw_free(fft_input);
        fftw_free(fft_output);
    }
};

FeatureExtractor::FeatureExtractor() : impl_(new Impl()) {}
FeatureExtractor::~FeatureExtractor() = default;

void FeatureExtractor::process(
    const float* audio, std::uint8_t* output_hwc) {
    if (audio == nullptr || output_hwc == nullptr) {
        throw std::invalid_argument("feature input/output must not be null");
    }

    Impl& workspace = *impl_;
    workspace.padded.fill(0.0);
    for (std::size_t i = 0; i < kAudioSamples; ++i) {
        workspace.padded[kFftSize / 2U + i] = audio[i];
    }

    const Tables& lookup = tables();
    for (int frame = 0; frame < kFrames; ++frame) {
        const int base = frame * kFrameHop;
        for (int sample = 0; sample < kFftSize; ++sample) {
            workspace.fft_input[sample] =
                workspace.padded[static_cast<std::size_t>(base + sample)] *
                lookup.window[static_cast<std::size_t>(sample)];
        }
        fftw_execute(workspace.fft_plan);
        for (int bin = 0; bin < kBins; ++bin) {
            const double real = workspace.fft_output[bin][0];
            const double imaginary = workspace.fft_output[bin][1];
            workspace.power[static_cast<std::size_t>(bin)] =
                real * real + imaginary * imaginary;
        }
        for (int mel = 0; mel < kMels; ++mel) {
            const int begin =
                lookup.mel_begin[static_cast<std::size_t>(mel)];
            const int count =
                lookup.mel_count[static_cast<std::size_t>(mel)];
            const int offset =
                lookup.mel_offset[static_cast<std::size_t>(mel)];
            double accumulator = 0.0;
            for (int item = 0; item < count; ++item) {
                accumulator +=
                    workspace.power[static_cast<std::size_t>(begin + item)] *
                    lookup.mel_weights[
                        static_cast<std::size_t>(offset + item)];
            }
            workspace.log_mel[matrix_index(mel, frame)] =
                10.0 * std::log10(accumulator + 1e-10);
        }
    }

    delta(workspace.log_mel, workspace.delta_one);
    delta(workspace.delta_one, workspace.delta_two);

    for (int mel = 0; mel < kMels; ++mel) {
        const int output_row = kMels - 1 - mel;
        for (int frame = 0; frame < kFrames; ++frame) {
            std::uint8_t* pixel = output_hwc +
                static_cast<std::size_t>(
                    (output_row * kFrames + frame) * 3);
            pixel[0] = quantize(
                workspace.log_mel[matrix_index(mel, frame)],
                kDbLow, kDbHigh);
            pixel[1] = quantize(
                workspace.delta_one[matrix_index(mel, frame)],
                -kDeltaOne, kDeltaOne);
            pixel[2] = quantize(
                workspace.delta_two[matrix_index(mel, frame)],
                -kDeltaTwo, kDeltaTwo);
        }
    }
}

}  // namespace audio_hid
