#include "AudioDecoder.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#include "../Core/Log.h"

#define MINIMP3_IMPLEMENTATION
#include "stb/minimp3.h"

extern "C" {
#include "stb/stb_vorbis.c"
}

namespace MuDX::Engine {

namespace {

constexpr std::uint32_t kTargetSampleRate = 44100;

// 任意の形式の float サンプル（インターリーブ）をステレオ16bit/44100Hzへ変換する。
void ConvertToTarget(const std::vector<float>& interleaved, std::uint32_t channels,
                     std::uint32_t sampleRate, DecodedAudio& outAudio) {
    outAudio.sampleRate = kTargetSampleRate;
    outAudio.channels = 2;
    outAudio.samples.clear();
    // 異常なサンプルレート（1Hz等）は変換後のフレーム数を際限なく
    // 膨らませて巨大確保になるため、実用範囲外は無効として扱う。
    if (channels == 0 || sampleRate < 4000 || sampleRate > 768000 || interleaved.empty()) {
        return;
    }
    const std::size_t frameCount = interleaved.size() / channels;
    const double ratio = static_cast<double>(sampleRate) / kTargetSampleRate;
    const std::size_t outFrames =
        static_cast<std::size_t>(static_cast<double>(frameCount) / ratio);
    outAudio.samples.resize(outFrames * 2);
    for (std::size_t i = 0; i < outFrames; ++i) {
        const double srcPos = static_cast<double>(i) * ratio;
        const std::size_t srcIndex = static_cast<std::size_t>(srcPos);
        const float frac = static_cast<float>(srcPos - static_cast<double>(srcIndex));
        const std::size_t nextIndex = std::min(srcIndex + 1, frameCount - 1);
        for (int channel = 0; channel < 2; ++channel) {
            const std::uint32_t srcChannel =
                channels == 1 ? 0 : static_cast<std::uint32_t>(channel);
            const float a = interleaved[srcIndex * channels + srcChannel];
            const float b = interleaved[nextIndex * channels + srcChannel];
            const float value = std::clamp(a + (b - a) * frac, -1.0f, 1.0f);
            outAudio.samples[i * 2 + channel] =
                static_cast<std::int16_t>(value * 32767.0f);
        }
    }
}

std::uint16_t ReadU16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

std::uint32_t ReadU32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

bool DecodeWav(const std::vector<std::uint8_t>& data, DecodedAudio& outAudio) {
    if (data.size() < 44 || std::memcmp(data.data(), "RIFF", 4) != 0 ||
        std::memcmp(data.data() + 8, "WAVE", 4) != 0) {
        return false;
    }
    std::uint16_t formatTag = 0;
    std::uint16_t channels = 0;
    std::uint32_t sampleRate = 0;
    std::uint16_t bitsPerSample = 0;
    const std::uint8_t* sampleData = nullptr;
    std::size_t sampleBytes = 0;

    std::size_t pos = 12;
    while (pos + 8 <= data.size()) {
        const std::uint8_t* chunk = data.data() + pos;
        const std::uint32_t chunkSize = ReadU32(chunk + 4);
        const std::size_t chunkData = pos + 8;
        if (chunkData + chunkSize > data.size()) {
            break;
        }
        if (std::memcmp(chunk, "fmt ", 4) == 0 && chunkSize >= 16) {
            formatTag = ReadU16(data.data() + chunkData);
            channels = ReadU16(data.data() + chunkData + 2);
            sampleRate = ReadU32(data.data() + chunkData + 4);
            bitsPerSample = ReadU16(data.data() + chunkData + 14);
            // WAVE_FORMAT_EXTENSIBLE は SubFormat の先頭2バイトが実際の形式。
            if (formatTag == 0xFFFE && chunkSize >= 40) {
                formatTag = ReadU16(data.data() + chunkData + 24);
            }
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            sampleData = data.data() + chunkData;
            sampleBytes = chunkSize;
        }
        pos = chunkData + chunkSize + (chunkSize & 1);
    }
    if (!sampleData || channels == 0 || sampleRate == 0) {
        return false;
    }

    std::vector<float> samples;
    if (formatTag == 1) { // PCM
        if (bitsPerSample == 8) {
            samples.resize(sampleBytes);
            for (std::size_t i = 0; i < sampleBytes; ++i) {
                samples[i] = (static_cast<float>(sampleData[i]) - 128.0f) / 128.0f;
            }
        } else if (bitsPerSample == 16) {
            const std::size_t count = sampleBytes / 2;
            samples.resize(count);
            for (std::size_t i = 0; i < count; ++i) {
                const auto value = static_cast<std::int16_t>(ReadU16(sampleData + i * 2));
                samples[i] = static_cast<float>(value) / 32768.0f;
            }
        } else if (bitsPerSample == 24) {
            const std::size_t count = sampleBytes / 3;
            samples.resize(count);
            for (std::size_t i = 0; i < count; ++i) {
                const std::uint8_t* p = sampleData + i * 3;
                std::int32_t value = static_cast<std::int32_t>(p[0]) |
                                     (static_cast<std::int32_t>(p[1]) << 8) |
                                     (static_cast<std::int32_t>(p[2]) << 16);
                if (value & 0x800000) {
                    value |= ~0xFFFFFF;
                }
                samples[i] = static_cast<float>(value) / 8388608.0f;
            }
        } else if (bitsPerSample == 32) {
            const std::size_t count = sampleBytes / 4;
            samples.resize(count);
            for (std::size_t i = 0; i < count; ++i) {
                const auto value = static_cast<std::int32_t>(ReadU32(sampleData + i * 4));
                samples[i] = static_cast<float>(value) / 2147483648.0f;
            }
        } else {
            return false;
        }
    } else if (formatTag == 3 && bitsPerSample == 32) { // IEEE float
        const std::size_t count = sampleBytes / 4;
        samples.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            float value = 0.0f;
            std::memcpy(&value, sampleData + i * 4, sizeof(float));
            samples[i] = std::isfinite(value) ? value : 0.0f;
        }
    } else {
        return false;
    }
    ConvertToTarget(samples, channels, sampleRate, outAudio);
    return outAudio.IsValid();
}

bool DecodeMp3(const std::vector<std::uint8_t>& data, DecodedAudio& outAudio) {
    mp3dec_t decoder;
    mp3dec_init(&decoder);
    std::vector<float> samples;
    std::uint32_t channels = 0;
    std::uint32_t sampleRate = 0;
    std::size_t pos = 0;
    mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    while (pos < data.size()) {
        mp3dec_frame_info_t info{};
        const int frameSamples = mp3dec_decode_frame(
            &decoder, data.data() + pos, static_cast<int>(data.size() - pos), pcm, &info);
        if (info.frame_bytes <= 0) {
            break;
        }
        pos += static_cast<std::size_t>(info.frame_bytes);
        if (frameSamples <= 0) {
            continue;
        }
        channels = static_cast<std::uint32_t>(info.channels);
        sampleRate = static_cast<std::uint32_t>(info.hz);
        const std::size_t count =
            static_cast<std::size_t>(frameSamples) * static_cast<std::size_t>(info.channels);
        for (std::size_t i = 0; i < count; ++i) {
            samples.push_back(static_cast<float>(pcm[i]) / 32768.0f);
        }
    }
    if (samples.empty() || channels == 0) {
        return false;
    }
    ConvertToTarget(samples, channels, sampleRate, outAudio);
    return outAudio.IsValid();
}

bool DecodeOgg(const std::vector<std::uint8_t>& data, DecodedAudio& outAudio) {
    int channels = 0;
    int sampleRate = 0;
    short* output = nullptr;
    const int frameCount = stb_vorbis_decode_memory(
        data.data(), static_cast<int>(data.size()), &channels, &sampleRate, &output);
    if (frameCount <= 0 || !output) {
        return false;
    }
    std::vector<float> samples(static_cast<std::size_t>(frameCount) *
                               static_cast<std::size_t>(channels));
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<float>(output[i]) / 32768.0f;
    }
    std::free(output);
    ConvertToTarget(samples, static_cast<std::uint32_t>(channels),
                    static_cast<std::uint32_t>(sampleRate), outAudio);
    return outAudio.IsValid();
}

std::string ToLowerExtension(const std::string& extension) {
    std::string lower = extension;
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return lower;
}

} // namespace

bool DecodeAudioMemory(const std::vector<std::uint8_t>& data, const std::string& extension,
                       DecodedAudio& outAudio) {
    const std::string lower = ToLowerExtension(extension);
    if (lower == ".wav") {
        return DecodeWav(data, outAudio);
    }
    if (lower == ".mp3") {
        return DecodeMp3(data, outAudio);
    }
    if (lower == ".ogg") {
        return DecodeOgg(data, outAudio);
    }
    return false;
}

bool DecodeAudioFile(const std::filesystem::path& path, DecodedAudio& outAudio) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        Core::LogError("Audio file not found");
        return false;
    }
    const std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(stream)),
                                         std::istreambuf_iterator<char>());
    return DecodeAudioMemory(data, path.extension().string(), outAudio);
}

} // namespace MuDX::Engine
