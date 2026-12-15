#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <mmreg.h> // WAVEFORMATEX
#include <xaudio2.h>
#include <wrl/client.h>

namespace MuDX::Platform {

// 波形の種類。効果音は矩形波、BGMの低音は三角波など用途で使い分ける。
enum class Waveform {
    Sine,     // 正弦波（柔らかい音）
    Square,   // 矩形波（チップチューン風の硬い音）
    Triangle, // 三角波（正弦波より少し明るい音）
};

// 音符ひとつ。周波数が0以下なら休符として扱う。
struct Note {
    float frequency;
    float seconds;
};

// MIDIノート番号（69 = A4 = 440Hz）から周波数へ変換する。
inline float MidiToFrequency(int midiNote) {
    return 440.0f * std::pow(2.0f, static_cast<float>(midiNote - 69) / 12.0f);
}

// XAudio2による音声再生。音声ファイルは使わず、波形をコードで生成して鳴らす。
// 効果音は音符の並び（メロディ断片）として渡し、BGMはループ再生する。
// 初期化に失敗した場合（音声デバイスがない等）は、再生を無効化して動作を続ける。
class AudioPlayer {
public:
    AudioPlayer() = default;
    ~AudioPlayer();

    AudioPlayer(const AudioPlayer&) = delete;
    AudioPlayer& operator=(const AudioPlayer&) = delete;

    bool Initialize();

    // 単音を鳴らす。
    void PlayTone(float frequency, float seconds, Waveform waveform, float volume);
    // 音符の並びを効果音として鳴らす（減衰する包絡で、プチッというノイズを避ける）。
    void PlayNotes(const Note* notes, std::size_t count, Waveform waveform, float volume);
    // メロディとベースの2声をループ再生する。両方の合計の長さは揃えること。
    void StartBgm(const Note* melody, std::size_t melodyCount,
                  const Note* bass, std::size_t bassCount,
                  float melodyVolume, float bassVolume);
    void StopBgm();

    void SetMuted(bool muted);
    bool IsMuted() const { return m_muted; }

private:
    struct VoiceSlot {
        IXAudio2SourceVoice* voice = nullptr;
        std::vector<std::int16_t> samples; // 再生中のバッファ（ボイスが参照する）
    };

    // 音符の並びからPCMサンプル列を生成する。sustained=true なら持続音、
    // false なら減衰する効果音向けの包絡を使う。
    std::vector<std::int16_t> GenerateSamples(const Note* notes, std::size_t count,
                                              Waveform waveform, float volume, bool sustained);
    IXAudio2SourceVoice* CreateVoice();
    VoiceSlot* AcquireVoiceSlot();

    Microsoft::WRL::ComPtr<IXAudio2> m_xaudio2;
    IXAudio2MasteringVoice* m_masteringVoice = nullptr;
    std::vector<VoiceSlot> m_voiceSlots;
    VoiceSlot m_bgmMelody;
    VoiceSlot m_bgmBass;
    bool m_initialized = false;
    bool m_comInitialized = false;
    bool m_muted = false;
};

} // namespace MuDX::Platform
