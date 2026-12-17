#pragma once

#include <algorithm>
#include <cmath>

namespace MuDX::Engine {

// 固定タイムステップの蓄積と、一時停止・コマ送り・時間倍率を管理する。
// Engine のゲームループから切り出した純粋な計算で、D3Dやウィンドウに依存しない。
//
// 使い方:
// - 毎フレーム Advance(frameTime) を呼び、返ってきた steps の回数だけ
//   固定ステップ更新を実行する。
// - simulationTime はフレーム単位で進むシステム（アニメーション・パーティクル）
//   向けの経過時間。通常時は frameTime * timeScale、一時停止中は
//   コマ送りで進んだ分（steps * fixedDeltaTime）になる。
// - 一時停止中は蓄積時間を破棄するため、再開時に一気に進むことはない。
class SimulationClock {
public:
    // 1フレームで実行する固定ステップの上限（雪だるま式の増加を防ぐ）。
    static constexpr int kMaxStepsPerFrame = 60;
    // コマ送り要求の保持上限（押し続け等で際限なく溜まらないようにする）。
    static constexpr int kMaxPendingSteps = 3600;

    struct AdvanceResult {
        int steps = 0;              // このフレームで実行する固定ステップ数
        float simulationTime = 0.0f; // フレーム単位システム向けの経過時間（秒）
    };

    void SetFixedDeltaTime(float fixedDeltaTime) {
        m_fixedDeltaTime = (std::isfinite(fixedDeltaTime) && fixedDeltaTime > 0.0f)
                               ? fixedDeltaTime
                               : (1.0f / 60.0f);
    }
    float GetFixedDeltaTime() const { return m_fixedDeltaTime; }

    // 時間倍率（1.0で通常速度）。負値・NaNは0（停止）として扱う。
    void SetTimeScale(float timeScale) {
        m_timeScale = std::isfinite(timeScale) ? std::clamp(timeScale, 0.0f, 4.0f) : 0.0f;
    }
    float GetTimeScale() const { return m_timeScale; }

    void SetPaused(bool paused) {
        if (m_paused == paused) {
            return;
        }
        m_paused = paused;
        // 一時停止の開始・解除のどちらでも蓄積を捨てる。
        // 解除時に溜まった時間が一気に進むのを防ぎ、古いコマ送り要求も残さない。
        m_accumulator = 0.0f;
        m_pendingSteps = 0;
    }
    bool IsPaused() const { return m_paused; }

    // コマ送りを1回分要求する。一時停止中のみ有効で、
    // 次の Advance でちょうど1ステップだけ進む。
    void RequestStep() {
        if (!m_paused) {
            return;
        }
        if (m_pendingSteps < kMaxPendingSteps) {
            ++m_pendingSteps;
        }
    }
    int GetPendingSteps() const { return m_pendingSteps; }

    // 蓄積とコマ送り要求を捨てる（Play開始・終了時など）。
    void Reset() {
        m_accumulator = 0.0f;
        m_pendingSteps = 0;
    }

    // フレーム経過時間から、このフレームで進めるシミュレーション量を求める。
    AdvanceResult Advance(float frameTime) {
        AdvanceResult result;
        if (!std::isfinite(frameTime) || frameTime < 0.0f) {
            frameTime = 0.0f;
        }
        if (m_paused) {
            // 一時停止中は実時間を溜め込まない。進むのはコマ送り要求分だけ。
            m_accumulator = 0.0f;
            result.steps = std::min(m_pendingSteps, kMaxStepsPerFrame);
            m_pendingSteps = 0;
            result.simulationTime = static_cast<float>(result.steps) * m_fixedDeltaTime;
            return result;
        }
        m_pendingSteps = 0; // 一時停止外のコマ送り要求は残さない
        const float scaledTime = frameTime * m_timeScale;
        m_accumulator += scaledTime;
        int steps = static_cast<int>(m_accumulator / m_fixedDeltaTime);
        if (steps > kMaxStepsPerFrame) {
            // 上限を超えた分は捨て、次フレーム以降へ持ち越さない。
            steps = kMaxStepsPerFrame;
            m_accumulator = 0.0f;
        } else {
            m_accumulator -= static_cast<float>(steps) * m_fixedDeltaTime;
        }
        result.steps = steps;
        result.simulationTime = scaledTime;
        return result;
    }

    float GetAccumulator() const { return m_accumulator; }

private:
    float m_fixedDeltaTime = 1.0f / 60.0f;
    float m_timeScale = 1.0f;
    bool m_paused = false;
    float m_accumulator = 0.0f;
    int m_pendingSteps = 0;
};

} // namespace MuDX::Engine
