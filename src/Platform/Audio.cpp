#include "Audio.h"

#include <algorithm>
#include <cmath>

#include "../Core/Log.h"

#pragma comment(lib, "xaudio2.lib")

namespace MuDX::Platform {

namespace {

constexpr std::uint32_t kSampleRate = 44100;
constexpr std::size_t kVoiceCount = 8;
constexpr float kPi = 3.14159265f;

// 位相（0.0〜1.0）から波形の値を返す（-1.0〜1.0）。
float WaveformValue(Waveform waveform, float phase) {
    switch (waveform) {
    case Waveform::Sine:
        return std::sin(phase * 2.0f * kPi);
    case Waveform::Square:
        // 矩形波は音量を抑えて耳障りさを減らす。
        return phase < 0.5f ? 0.6f : -0.6f;
    case Waveform::Triangle:
        return 2.0f * std::abs(2.0f * phase - 1.0f) - 1.0f;
    }
    return 0.0f;
}

} // namespace

AudioPlayer::~AudioPlayer() {
    StopBgm();
    for (VoiceSlot& slot : m_voiceSlots) {
        if (slot.voice) {
            slot.voice->DestroyVoice();
        }
    }
    if (m_bgmMelody.voice) {
        m_bgmMelody.voice->DestroyVoice();
    }
    if (m_bgmBass.voice) {
        m_bgmBass.voice->DestroyVoice();
    }
    if (m_masteringVoice) {
        m_masteringVoice->DestroyVoice();
    }
    m_xaudio2.Reset();
    if (m_comInitialized) {
        CoUninitialize();
    }
}

bool AudioPlayer::Initialize() {
    // XAudio2にはCOMの初期化が必要。既に別のモードで初期化済みでも続行する。
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    m_comInitialized = SUCCEEDED(hrCo);
    if (FAILED(hrCo) && hrCo != RPC_E_CHANGED_MODE) {
        Core::LogError("CoInitializeEx (audio) failed");
        return false;
    }

    HRESULT hr = XAudio2Create(&m_xaudio2, 0, XAUDIO2_DEFAULT_PROCESSOR);
    if (FAILED(hr)) {
        Core::LogError("XAudio2Create failed");
        return false;
    }
    hr = m_xaudio2->CreateMasteringVoice(&m_masteringVoice);
    if (FAILED(hr)) {
        Core::LogError("CreateMasteringVoice failed");
        return false;
    }

    m_voiceSlots.resize(kVoiceCount);
    for (VoiceSlot& slot : m_voiceSlots) {
        slot.voice = CreateVoice();
        if (!slot.voice) {
            return false;
        }
    }
    m_bgmMelody.voice = CreateVoice();
    m_bgmBass.voice = CreateVoice();
    if (!m_bgmMelody.voice || !m_bgmBass.voice) {
        return false;
    }

    m_initialized = true;
    Core::LogInfo("AudioPlayer initialized");
    return true;
}

IXAudio2SourceVoice* AudioPlayer::CreateVoice() {
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = kSampleRate;
    format.wBitsPerSample = 16;
    format.nBlockAlign = format.nChannels * format.wBitsPerSample / 8;
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;

    IXAudio2SourceVoice* voice = nullptr;
    const HRESULT hr = m_xaudio2->CreateSourceVoice(&voice, &format);
    if (FAILED(hr)) {
        Core::LogError("CreateSourceVoice failed");
        return nullptr;
    }
    return voice;
}

std::vector<std::int16_t> AudioPlayer::GenerateSamples(const Note* notes, std::size_t count,
                                                       Waveform waveform, float volume,
                                                       bool sustained) {
    float totalSeconds = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        totalSeconds += notes[i].seconds;
    }
    std::vector<std::int16_t> samples(
        static_cast<std::size_t>(totalSeconds * kSampleRate) + 1, 0);

    std::size_t offset = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const Note& note = notes[i];
        const std::size_t noteSamples =
            static_cast<std::size_t>(note.seconds * kSampleRate);
        if (note.frequency <= 0.0f) {
            offset += noteSamples; // 休符
            continue;
        }
        const float attackSeconds = std::min(0.005f, note.seconds * 0.2f);
        const float releaseSeconds = sustained ? std::min(0.03f, note.seconds * 0.3f) : 0.0f;
        for (std::size_t s = 0; s < noteSamples && offset + s < samples.size(); ++s) {
            const float t = static_cast<float>(s) / kSampleRate;
            const float phase = std::fmod(t * note.frequency, 1.0f);

            // 包絡: 立ち上がりは短く、効果音は指数減衰、BGMは持続して最後に弱める。
            float envelope = 1.0f;
            if (t < attackSeconds) {
                envelope = t / attackSeconds;
            } else if (!sustained) {
                envelope = std::exp(-4.0f * (t - attackSeconds) / note.seconds);
            } else if (t > note.seconds - releaseSeconds) {
                envelope = (note.seconds - t) / releaseSeconds;
            }

            const float value = WaveformValue(waveform, phase) * envelope * volume;
            const float clamped = std::clamp(value, -1.0f, 1.0f);
            samples[offset + s] = static_cast<std::int16_t>(clamped * 32767.0f);
        }
        offset += noteSamples;
    }
    return samples;
}

AudioPlayer::VoiceSlot* AudioPlayer::AcquireVoiceSlot() {
    for (VoiceSlot& slot : m_voiceSlots) {
        XAUDIO2_VOICE_STATE state{};
        slot.voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        if (state.BuffersQueued == 0) {
            return &slot;
        }
    }
    // 空きがなければ先頭のボイスを止めて再利用する。
    VoiceSlot& slot = m_voiceSlots.front();
    slot.voice->Stop(0);
    slot.voice->FlushSourceBuffers();
    return &slot;
}

void AudioPlayer::PlayTone(float frequency, float seconds, Waveform waveform, float volume) {
    const Note note{frequency, seconds};
    PlayNotes(&note, 1, waveform, volume);
}

void AudioPlayer::PlayNotes(const Note* notes, std::size_t count, Waveform waveform,
                            float volume) {
    if (!m_initialized || count == 0) {
        return;
    }
    VoiceSlot* slot = AcquireVoiceSlot();
    // 再生中のバッファを差し替える前に、必ず停止してからサンプルを置き換える。
    slot->voice->Stop(0);
    slot->voice->FlushSourceBuffers();
    slot->samples = GenerateSamples(notes, count, waveform, volume, false);

    XAUDIO2_BUFFER buffer{};
    buffer.AudioBytes = static_cast<UINT32>(slot->samples.size() * sizeof(std::int16_t));
    buffer.pAudioData = reinterpret_cast<const BYTE*>(slot->samples.data());
    buffer.Flags = XAUDIO2_END_OF_STREAM;

    if (SUCCEEDED(slot->voice->SubmitSourceBuffer(&buffer))) {
        slot->voice->Start(0);
    }
}

void AudioPlayer::StartBgm(const Note* melody, std::size_t melodyCount,
                           const Note* bass, std::size_t bassCount,
                           float melodyVolume, float bassVolume) {
    if (!m_initialized) {
        return;
    }
    StopBgm();

    const auto startLoop = [this](VoiceSlot& slot, const Note* notes, std::size_t count,
                                  Waveform waveform, float volume) {
        slot.samples = GenerateSamples(notes, count, waveform, volume, true);
        XAUDIO2_BUFFER buffer{};
        buffer.AudioBytes = static_cast<UINT32>(slot.samples.size() * sizeof(std::int16_t));
        buffer.pAudioData = reinterpret_cast<const BYTE*>(slot.samples.data());
        buffer.LoopCount = XAUDIO2_LOOP_INFINITE;
        if (SUCCEEDED(slot.voice->SubmitSourceBuffer(&buffer))) {
            slot.voice->Start(0);
        }
    };
    startLoop(m_bgmMelody, melody, melodyCount, Waveform::Square, melodyVolume);
    startLoop(m_bgmBass, bass, bassCount, Waveform::Triangle, bassVolume);
}

void AudioPlayer::StopBgm() {
    if (!m_initialized) {
        return;
    }
    for (VoiceSlot* slot : {&m_bgmMelody, &m_bgmBass}) {
        if (slot->voice) {
            slot->voice->Stop(0);
            slot->voice->FlushSourceBuffers();
        }
    }
}

void AudioPlayer::SetMuted(bool muted) {
    m_muted = muted;
    if (m_masteringVoice) {
        m_masteringVoice->SetVolume(muted ? 0.0f : 1.0f);
    }
}

} // namespace MuDX::Platform
