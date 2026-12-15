#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace MuDX::Engine {

// デコード済み音声。再生側が扱いやすいよう、常にステレオ16bit/44100Hzへ変換する。
struct DecodedAudio {
    std::vector<std::int16_t> samples; // インターリーブ（L,R,L,R...）
    std::uint32_t sampleRate = 44100;
    std::uint32_t channels = 2;

    bool IsValid() const { return !samples.empty(); }
    float GetDurationSeconds() const {
        return channels == 0 ? 0.0f
                             : static_cast<float>(samples.size() / channels) /
                                   static_cast<float>(sampleRate);
    }
};

// WAV / MP3 / OGG をデコードする。拡張子で形式を判定する。
bool DecodeAudioFile(const std::filesystem::path& path, DecodedAudio& outAudio);
bool DecodeAudioMemory(const std::vector<std::uint8_t>& data, const std::string& extension,
                       DecodedAudio& outAudio);

} // namespace MuDX::Engine
