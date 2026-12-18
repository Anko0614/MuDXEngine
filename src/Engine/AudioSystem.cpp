#include "AudioSystem.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vector>

#include "../Core/Log.h"
#include "AudioDecoder.h"
#include "Scene.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <xaudio2.h>
#include <wrl/client.h>
#pragma comment(lib, "xaudio2.lib")
#endif

namespace MuDX::Engine {

namespace {

constexpr int kMaxVoices = 32;

std::wstring Utf8ToWide(const std::string& text) {
#if defined(_WIN32)
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), length);
    wide.resize(static_cast<std::size_t>(length - 1));
    return wide;
#else
    return std::wstring(text.begin(), text.end());
#endif
}

} // namespace

struct AudioSystem::Impl {
    std::map<std::string, DecodedAudio> sounds;

#if defined(_WIN32)
    Microsoft::WRL::ComPtr<IXAudio2> xaudio;
    IXAudio2MasteringVoice* masteringVoice = nullptr;

    struct Voice {
        IXAudio2SourceVoice* voice = nullptr;
        bool inUse = false;
        bool paused = false; // 一時停止中（Startで続きから再開できる）
        std::uint32_t entityId = 0; // シーン音源の所有エンティティ（0は単発再生）
    };
    std::vector<Voice> voices;

    bool CreateVoice(Voice& outVoice) {
        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = 2;
        format.nSamplesPerSec = 44100;
        format.wBitsPerSample = 16;
        format.nBlockAlign = format.nChannels * format.wBitsPerSample / 8;
        format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
        const HRESULT hr = xaudio->CreateSourceVoice(&outVoice.voice, &format);
        return SUCCEEDED(hr);
    }

    void ReleaseVoices() {
        for (Voice& voice : voices) {
            if (voice.voice) {
                voice.voice->Stop(0);
                voice.voice->DestroyVoice();
                voice.voice = nullptr;
            }
        }
        voices.clear();
    }
#endif
};

AudioSystem::AudioSystem() : m_impl(std::make_unique<Impl>()) {}

AudioSystem::~AudioSystem() {
#if defined(_WIN32)
    m_impl->ReleaseVoices();
    if (m_impl->masteringVoice) {
        m_impl->masteringVoice->DestroyVoice();
        m_impl->masteringVoice = nullptr;
    }
#endif
}

bool AudioSystem::Initialize() {
#if defined(_WIN32)
    const HRESULT hr = XAudio2Create(&m_impl->xaudio, 0, XAUDIO2_DEFAULT_PROCESSOR);
    if (FAILED(hr)) {
        Core::LogError("XAudio2Create failed; audio will be silent");
        return false;
    }
    if (FAILED(m_impl->xaudio->CreateMasteringVoice(&m_impl->masteringVoice))) {
        Core::LogError("CreateMasteringVoice failed; audio will be silent");
        m_impl->xaudio.Reset();
        return false;
    }
    m_available = true;
    Core::LogInfo("Audio initialized");
    return true;
#else
    // Windows以外では無音（デコードのみ動作する）。
    return false;
#endif
}

void AudioSystem::Play(const std::string& relativePath, float volume, bool loop, float pitch) {
    PlayInternal(relativePath, volume, loop, pitch, 0);
}

void AudioSystem::PlayInternal(const std::string& relativePath, float volume, bool loop,
                               float pitch, std::uint32_t entityId) {
    if (relativePath.empty()) {
        return;
    }
    auto it = m_impl->sounds.find(relativePath);
    if (it == m_impl->sounds.end()) {
        if (m_failedPaths.count(relativePath) > 0) {
            return;
        }
        DecodedAudio decoded;
        const std::filesystem::path fullPath =
            std::filesystem::path(m_assetBaseDirectory) / std::filesystem::path(Utf8ToWide(relativePath));
        if (!DecodeAudioFile(fullPath, decoded)) {
            Core::LogError("Audio load failed: " + relativePath);
            m_failedPaths.insert(relativePath);
            return;
        }
        Core::LogInfo("Audio loaded: " + relativePath);
        it = m_impl->sounds.emplace(relativePath, std::move(decoded)).first;
    }
#if defined(_WIN32)
    if (!m_available) {
        return;
    }
    Impl::Voice* freeVoice = nullptr;
    for (Impl::Voice& voice : m_impl->voices) {
        if (!voice.inUse) {
            freeVoice = &voice;
            break;
        }
    }
    if (!freeVoice) {
        if (static_cast<int>(m_impl->voices.size()) >= kMaxVoices) {
            // 一時停止中に溜まった単発音などで上限に達した場合は、
            // 無言で捨てずログに残す（鳴らない原因が追えるように）。
            Core::LogWarning("Audio voice limit reached; playback dropped: " + relativePath);
            return;
        }
        m_impl->voices.push_back(Impl::Voice{});
        freeVoice = &m_impl->voices.back();
        if (!m_impl->CreateVoice(*freeVoice)) {
            m_impl->voices.pop_back();
            return;
        }
    }
    const DecodedAudio& sound = it->second;
    XAUDIO2_BUFFER buffer{};
    buffer.AudioBytes = static_cast<UINT32>(sound.samples.size() * sizeof(std::int16_t));
    buffer.pAudioData = reinterpret_cast<const BYTE*>(sound.samples.data());
    buffer.Flags = XAUDIO2_END_OF_STREAM;
    buffer.LoopCount = loop ? XAUDIO2_LOOP_INFINITE : 0;
    freeVoice->voice->Stop(0);
    freeVoice->voice->FlushSourceBuffers();
    if (FAILED(freeVoice->voice->SubmitSourceBuffer(&buffer))) {
        return;
    }
    // std::clamp はNaNをそのまま通すため、非有限値は既定値へ落とす。
    freeVoice->voice->SetVolume(
        std::isfinite(volume) ? std::clamp(volume, 0.0f, 4.0f) : 1.0f);
    freeVoice->voice->SetFrequencyRatio(
        std::isfinite(pitch) ? std::clamp(pitch, 0.25f, 4.0f) : 1.0f);
    // 一時停止中は開始せず、再開時に先頭から鳴らす。
    freeVoice->paused = m_paused;
    if (!m_paused) {
        freeVoice->voice->Start(0);
    }
    freeVoice->inUse = true;
    freeVoice->entityId = entityId;
#else
    (void)volume;
    (void)loop;
    (void)pitch;
    (void)entityId;
#endif
}

void AudioSystem::StopAll() {
    // ボイスを止めるだけにし、一時停止状態は保持する。スクリプトの
    // StopAll でエディタの一時停止が解除されたり、シーン遷移で遷移先の
    // 音が一瞬鳴ったりしないようにするため。一時停止の解除は
    // ResumeAll（Play終了時など）が明示的に行う。
#if defined(_WIN32)
    for (Impl::Voice& voice : m_impl->voices) {
        if (voice.voice) {
            voice.voice->Stop(0);
            voice.voice->FlushSourceBuffers();
        }
        voice.inUse = false;
        voice.paused = false;
        voice.entityId = 0;
    }
#endif
}

void AudioSystem::PauseAll() {
    m_paused = true;
#if defined(_WIN32)
    // Stop はバッファ位置を保ったまま止めるため、Start で続きから再開できる。
    for (Impl::Voice& voice : m_impl->voices) {
        if (voice.inUse && voice.voice && !voice.paused) {
            voice.voice->Stop(0);
            voice.paused = true;
        }
    }
#endif
}

void AudioSystem::ResumeAll() {
    m_paused = false;
#if defined(_WIN32)
    for (Impl::Voice& voice : m_impl->voices) {
        if (voice.inUse && voice.voice && voice.paused) {
            voice.voice->Start(0);
            voice.paused = false;
        }
    }
#endif
}

void AudioSystem::SetMasterVolume(float volume) {
#if defined(_WIN32)
    if (m_impl->masteringVoice) {
        m_impl->masteringVoice->SetVolume(
            std::isfinite(volume) ? std::clamp(volume, 0.0f, 4.0f) : 1.0f);
    }
#else
    (void)volume;
#endif
}

void AudioSystem::PlaySceneSources(const Scene& scene) {
    for (const Entity& entity : scene.GetEntities()) {
        if (entity.audioSource && entity.audioSource->playOnStart) {
            PlayInternal(entity.audioSource->clipPath, entity.audioSource->volume,
                         entity.audioSource->loop, entity.audioSource->pitch, entity.id);
        }
    }
}

void AudioSystem::SetSceneSourceParameters(std::uint32_t entityId, float volume, float pitch) {
#if defined(_WIN32)
    for (Impl::Voice& voice : m_impl->voices) {
        if (voice.inUse && voice.voice && voice.entityId == entityId) {
            voice.voice->SetVolume(std::clamp(volume, 0.0f, 4.0f));
            voice.voice->SetFrequencyRatio(std::clamp(pitch, 0.25f, 4.0f));
        }
    }
#else
    (void)entityId;
    (void)volume;
    (void)pitch;
#endif
}

void AudioSystem::RestartSceneSource(const Scene& scene, std::uint32_t entityId) {
#if defined(_WIN32)
    for (Impl::Voice& voice : m_impl->voices) {
        if (voice.entityId == entityId) {
            if (voice.voice) {
                voice.voice->Stop(0);
                voice.voice->FlushSourceBuffers();
            }
            voice.inUse = false;
            voice.paused = false;
            voice.entityId = 0;
        }
    }
#endif
    const Entity* entity = scene.FindEntity(entityId);
    if (entity && entity->audioSource && entity->audioSource->playOnStart) {
        // Inspectorでクリップを差し替えた直後でも鳴るよう、対象パスの
        // 読み込み失敗記録を消してから再生し直す（ファイル追加後の再試行用）。
        m_failedPaths.erase(entity->audioSource->clipPath);
        PlayInternal(entity->audioSource->clipPath, entity->audioSource->volume,
                     entity->audioSource->loop, entity->audioSource->pitch, entityId);
    }
}

void AudioSystem::Update() {
#if defined(_WIN32)
    for (Impl::Voice& voice : m_impl->voices) {
        if (!voice.inUse || !voice.voice) {
            continue;
        }
        XAUDIO2_VOICE_STATE state{};
        voice.voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        if (state.BuffersQueued == 0) {
            voice.inUse = false;
            voice.entityId = 0;
        }
    }
#endif
}

} // namespace MuDX::Engine
