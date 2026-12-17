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
        // このフレームのステップ用入力（エッジ・マウス移動量）を破棄するか。
        // Advance 時点の一時停止状態で決まるため、FrameUpdate 内で再開しても
        // 一時停止中に溜まった入力はステップへ漏れない。倍率0の間も破棄する。
        bool discardStepInput = false;
    };

    void SetFixedDeltaTime(float fixedDeltaTime) {
        m_fixedDeltaTime = (std::isfinite(fixedDeltaTime) && fixedDeltaTime > 0.0f)
                               ? fixedDeltaTime
                               : (1.0f / 60.0f);
    }
    float GetFixedDeltaTime() const { return m_fixedDeltaTime; }

    // 時間倍率（1.0で通常速度）。非有限値（NaN・無限大）は無効値として
    // 無視し現在値を保つ。有限値は0〜4へ丸める（負値は0＝停止）。
    void SetTimeScale(float timeScale) {
        if (!std::isfinite(timeScale)) {
            return;
        }
        m_timeScale = std::clamp(timeScale, 0.0f, 4.0f);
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
            // 上限で実行しきれなかった要求は捨てず、次フレームへ残す。
            m_accumulator = 0.0f;
            result.steps = std::min(m_pendingSteps, kMaxStepsPerFrame);
            m_pendingSteps -= result.steps;
            result.simulationTime = static_cast<float>(result.steps) * m_fixedDeltaTime;
            result.discardStepInput = true;
            return result;
        }
        m_pendingSteps = 0; // 一時停止外のコマ送り要求は残さない
        const float scaledTime = frameTime * m_timeScale;
        // int への変換前に上限と比較する（巨大な蓄積でも未定義動作にならない）。
        const double totalTime = static_cast<double>(m_accumulator) + scaledTime;
        const double stepCount = totalTime / static_cast<double>(m_fixedDeltaTime);
        int steps = 0;
        double discardedTime = 0.0;
        if (stepCount >= static_cast<double>(kMaxStepsPerFrame)) {
            steps = kMaxStepsPerFrame;
            // 上限を超えたステップ分は捨てるが、1ステップ未満の端数は残す。
            const double remainder =
                totalTime - std::floor(stepCount) * static_cast<double>(m_fixedDeltaTime);
            discardedTime = totalTime - static_cast<double>(steps) * m_fixedDeltaTime - remainder;
            m_accumulator = static_cast<float>(remainder);
        } else {
            steps = static_cast<int>(stepCount);
            m_accumulator =
                static_cast<float>(totalTime - static_cast<double>(steps) * m_fixedDeltaTime);
        }
        if (m_accumulator < 0.0f) {
            m_accumulator = 0.0f; // 丸めで負にならないようにする
        }
        result.steps = steps;
        // 上限で切り捨てた分は simulationTime からも引く。引かないと
        // アニメーション時間だけが物理時間より恒久的に先行してしまう。
        result.simulationTime = scaledTime - static_cast<float>(discardedTime);
        if (result.simulationTime < 0.0f) {
            result.simulationTime = 0.0f;
        }
        // 倍率0の間はステップが走らないため、一時停止中と同じく入力を破棄する
        // （倍率を戻したときに古いエッジが一気に適用されないように）。
        result.discardStepInput = m_timeScale <= 0.0f;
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
