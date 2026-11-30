#include "audio_capture.hpp"

#include <alsa/asoundlib.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace audio_hid {
namespace {

void check_alsa(int status, const char* operation) {
    if (status < 0) {
        throw std::runtime_error(
            std::string(operation) + ": " + snd_strerror(status));
    }
}

bool configure_pcm(
    snd_pcm_t* pcm,
    const AudioCaptureConfig& config,
    snd_pcm_access_t access,
    snd_pcm_uframes_t& period_frames) {
    snd_pcm_hw_params_t* parameters = nullptr;
    snd_pcm_hw_params_alloca(&parameters);
    if (snd_pcm_hw_params_any(pcm, parameters) < 0 ||
        snd_pcm_hw_params_set_access(pcm, parameters, access) < 0 ||
        snd_pcm_hw_params_set_format(
            pcm, parameters, SND_PCM_FORMAT_S16_LE) < 0 ||
        snd_pcm_hw_params_set_channels(pcm, parameters, 1U) < 0) {
        return false;
    }

    unsigned int rate = config.source_rate;
    int direction = 0;
    if (snd_pcm_hw_params_set_rate_near(
            pcm, parameters, &rate, &direction) < 0 ||
        rate != config.source_rate) {
        return false;
    }
    period_frames =
        static_cast<snd_pcm_uframes_t>(config.period_frames);
    if (snd_pcm_hw_params_set_period_size_near(
            pcm, parameters, &period_frames, &direction) < 0 ||
        snd_pcm_hw_params(pcm, parameters) < 0) {
        return false;
    }
    return true;
}

bool read_wav_raw(
    const std::string& path, int& rate, std::vector<std::int16_t>& samples) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return false;
    }
    char riff[12];
    if (std::fread(riff, 1, 12, file) != 12 ||
        std::memcmp(riff, "RIFF", 4) != 0 ||
        std::memcmp(riff + 8, "WAVE", 4) != 0) {
        std::fclose(file);
        return false;
    }

    std::uint16_t audio_format = 0;
    std::uint16_t channels = 0;
    std::uint16_t bits = 0;
    std::uint32_t sample_rate = 0;
    std::vector<std::uint8_t> data;
    while (true) {
        char id[4];
        std::uint32_t size = 0;
        if (std::fread(id, 1, 4, file) != 4 ||
            std::fread(&size, 4, 1, file) != 1) {
            break;
        }
        if (std::memcmp(id, "fmt ", 4) == 0) {
            if (size < 16U) {
                std::fclose(file);
                return false;
            }
            std::uint32_t byte_rate = 0;
            std::uint16_t block_align = 0;
            std::fread(&audio_format, 2, 1, file);
            std::fread(&channels, 2, 1, file);
            std::fread(&sample_rate, 4, 1, file);
            std::fread(&byte_rate, 4, 1, file);
            std::fread(&block_align, 2, 1, file);
            std::fread(&bits, 2, 1, file);
            if (size > 16U) {
                std::fseek(file, static_cast<long>(size - 16U), SEEK_CUR);
            }
        } else if (std::memcmp(id, "data", 4) == 0) {
            data.resize(size);
            if (std::fread(data.data(), 1, size, file) != size) {
                std::fclose(file);
                return false;
            }
            break;
        } else {
            std::fseek(
                file, static_cast<long>(size + (size & 1U)), SEEK_CUR);
        }
    }
    std::fclose(file);

    if (audio_format != 1U || channels != 1U || bits != 16U ||
        data.size() < 2U) {
        return false;
    }
    rate = static_cast<int>(sample_rate);
    samples.resize(data.size() / 2U);
    std::memcpy(samples.data(), data.data(), samples.size() * 2U);
    return true;
}

}  // namespace

struct AudioCapture::Impl {
    snd_pcm_t* pcm = nullptr;
    AudioCaptureConfig config;
    snd_pcm_uframes_t period_frames = 0;
    bool mmap = false;
    bool xrun = false;
    int pending_sum = 0;
    int pending_count = 0;
    std::vector<std::int16_t> period;

    explicit Impl(AudioCaptureConfig value) : config(std::move(value)) {
        if (config.source_rate != 48000U) {
            throw std::invalid_argument(
                "microphone source_rate must be 48000 for 3:1 downsampling");
        }
        std::string device = config.device;
        const std::size_t colon = device.find(':');
        if (colon != std::string::npos) {
            bool numeric = colon + 1U < device.size();
            for (std::size_t index = colon + 1U; index < device.size(); ++index) {
                const char character = device[index];
                if (character != '.' &&
                    (character < '0' || character > '9')) {
                    numeric = false;
                    break;
                }
            }
            if (numeric) {
                for (char& character : device) {
                    if (character == '.') {
                        character = ',';
                    }
                }
            }
        }
        config.device = device;
        check_alsa(
            snd_pcm_open(
                &pcm, config.device.c_str(), SND_PCM_STREAM_CAPTURE, 0),
            "snd_pcm_open");

        if (config.prefer_mmap) {
            mmap = configure_pcm(
                pcm, config, SND_PCM_ACCESS_MMAP_INTERLEAVED, period_frames);
        }
        if (!mmap) {
            snd_pcm_drop(pcm);
            if (!configure_pcm(
                    pcm, config, SND_PCM_ACCESS_RW_INTERLEAVED,
                    period_frames)) {
                snd_pcm_close(pcm);
                pcm = nullptr;
                throw std::runtime_error("failed to configure ALSA capture");
            }
        }
        check_alsa(snd_pcm_prepare(pcm), "snd_pcm_prepare");
        if (mmap && snd_pcm_start(pcm) < 0) {
            mmap = false;
            snd_pcm_drop(pcm);
            if (!configure_pcm(
                    pcm, config, SND_PCM_ACCESS_RW_INTERLEAVED,
                    period_frames)) {
                snd_pcm_close(pcm);
                pcm = nullptr;
                throw std::runtime_error("failed to configure ALSA readi");
            }
            check_alsa(snd_pcm_prepare(pcm), "snd_pcm_prepare");
        }
        period.resize(static_cast<std::size_t>(period_frames));
    }

    ~Impl() {
        if (pcm != nullptr) {
            snd_pcm_drop(pcm);
            snd_pcm_close(pcm);
        }
    }

    snd_pcm_sframes_t capture_period() {
        if (!mmap) {
            return snd_pcm_readi(pcm, period.data(), period_frames);
        }

        const int wait_status = snd_pcm_wait(pcm, 1000);
        if (wait_status <= 0) {
            return wait_status == 0 ? -ETIMEDOUT : wait_status;
        }
        const snd_pcm_channel_area_t* areas = nullptr;
        snd_pcm_uframes_t offset = 0;
        snd_pcm_uframes_t frames = period_frames;
        int status = snd_pcm_mmap_begin(pcm, &areas, &offset, &frames);
        if (status < 0) {
            return status;
        }
        const auto* base = static_cast<const std::uint8_t*>(areas[0].addr);
        const std::size_t first_byte = areas[0].first / 8U;
        const std::size_t step_bytes = areas[0].step / 8U;
        for (snd_pcm_uframes_t frame = 0; frame < frames; ++frame) {
            std::int16_t sample = 0;
            std::memcpy(
                &sample,
                base + first_byte +
                    static_cast<std::size_t>(offset + frame) * step_bytes,
                sizeof(sample));
            period[static_cast<std::size_t>(frame)] = sample;
        }
        const snd_pcm_sframes_t committed =
            snd_pcm_mmap_commit(pcm, offset, frames);
        return committed < 0 ? committed : static_cast<snd_pcm_sframes_t>(frames);
    }
};

AudioCapture::AudioCapture(const AudioCaptureConfig& config)
    : impl_(new Impl(config)) {}
AudioCapture::~AudioCapture() = default;

std::size_t AudioCapture::read_16k(float* output, std::size_t capacity) {
    if (output == nullptr || capacity == 0U) {
        throw std::invalid_argument("audio output buffer is invalid");
    }

    snd_pcm_sframes_t frames = impl_->capture_period();
    if (frames < 0) {
        const int recovered = snd_pcm_recover(
            impl_->pcm, static_cast<int>(frames), 1);
        if (recovered < 0) {
            check_alsa(recovered, "ALSA capture recovery");
        }
        impl_->xrun = true;
        return 0U;
    }

    std::size_t produced = 0;
    for (snd_pcm_sframes_t i = 0; i < frames; ++i) {
        impl_->pending_sum += impl_->period[static_cast<std::size_t>(i)];
        ++impl_->pending_count;
        if (impl_->pending_count == 3) {
            if (produced >= capacity) {
                throw std::runtime_error("16 kHz output capacity is too small");
            }
            output[produced++] =
                (impl_->pending_sum / 3.0F) / 32768.0F;
            impl_->pending_sum = 0;
            impl_->pending_count = 0;
        }
    }
    return produced;
}

bool AudioCapture::using_mmap() const { return impl_->mmap; }

bool AudioCapture::consume_xrun() {
    const bool value = impl_->xrun;
    impl_->xrun = false;
    return value;
}

bool read_wav_16k(const std::string& path, std::vector<float>& samples) {
    int rate = 0;
    std::vector<std::int16_t> pcm;
    if (!read_wav_raw(path, rate, pcm) ||
        (rate != 16000 && rate != 48000)) {
        return false;
    }

    samples.clear();
    if (rate == 16000) {
        samples.reserve(pcm.size());
        for (const std::int16_t sample : pcm) {
            samples.push_back(sample / 32768.0F);
        }
        return true;
    }

    samples.reserve(pcm.size() / 3U);
    for (std::size_t i = 0; i + 2U < pcm.size(); i += 3U) {
        const float average =
            (static_cast<int>(pcm[i]) + pcm[i + 1U] + pcm[i + 2U]) /
            3.0F;
        samples.push_back(average / 32768.0F);
    }
    return true;
}

}  // namespace audio_hid
