#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace MuDX::Engine {

class Scene;

// 音声再生（XAudio2）。効果音とBGMを再生する。
// 音声デバイスが使えない環境では無音で動作を続ける。
class AudioSystem {
public:
    AudioSystem();
    ~AudioSystem();
    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;

    bool Initialize();
    bool IsAvailable() const { return m_available; }

    // アセット相対パスの解決基準フォルダ。
    void SetAssetBaseDirectory(const std::wstring& directory) { m_assetBaseDirectory = directory; }

    // 音声を再生する。loop が true なら止めるまで繰り返す。
    void Play(const std::string& relativePath, float volume = 1.0f, bool loop = false,
              float pitch = 1.0f);
    // 再生中の音声をすべて止める。
    void StopAll();
    // 再生中の音声を一時停止する（ボイスの再生位置は保たれる）。
    // 一時停止中に再生を始めた音声も、再開するまで鳴らない。
    void PauseAll();
    // 一時停止中の音声を続きから再開する。
    void ResumeAll();
    bool IsPaused() const { return m_paused; }
    // 全体の音量（0で無音）。
    void SetMasterVolume(float volume);

    // シーン開始時: playOnStart の AudioSource を再生する。
    void PlaySceneSources(const Scene& scene);
    // Play中のInspector編集用: 再生中のシーン音源へ音量・ピッチを即時反映する。
    void SetSceneSourceParameters(std::uint32_t entityId, float volume, float pitch);
    // Play中のInspector編集用: クリップ・ループ変更時にシーン音源を再生し直す
    // （playOnStart が false なら止めるだけ）。
    void RestartSceneSource(const Scene& scene, std::uint32_t entityId);
    // 終了したボイスを回収する（フレームごとに呼ぶ）。
    void Update();
    // 指定パスの読み込み失敗記録を忘れる（エディタのアセット操作用）。
    // ファイルの移動・改名・削除後に再試行できるようにする。
    void ForgetFailedPath(const std::string& relativePath) {
        m_failedPaths.erase(relativePath);
    }

private:
    // entityId が0でない場合はシーン音源としてボイスへ紐付ける（Play中の値反映用）。
    void PlayInternal(const std::string& relativePath, float volume, bool loop, float pitch,
                      std::uint32_t entityId);
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    bool m_available = false;
    bool m_paused = false; // 一時停止中か（PauseAll/ResumeAll）
    std::wstring m_assetBaseDirectory;
    std::set<std::string> m_failedPaths; // 読み込み失敗済み（ログ連発を防ぐ）
};

} // namespace MuDX::Engine
