#pragma once

namespace MuDX::Graphics {

// MSAA倍率の正規化（D3D非依存の純粋な計算。設定値の検証に使う）。
// 対応倍率は 1（無効）/ 2 / 4 / 8 のみ。不正値は近い対応値へ丸める。
inline int NormalizeMsaaSamples(int requested) {
    if (requested <= 1) {
        return 1;
    }
    if (requested < 3) {
        return 2;
    }
    if (requested < 6) {
        return 4;
    }
    return 8;
}

// ハードウェア非対応時のフォールバック用に、1段下の倍率を返す。
inline int NextLowerMsaaSamples(int samples) {
    const int normalized = NormalizeMsaaSamples(samples);
    return normalized > 1 ? normalized / 2 : 1;
}

} // namespace MuDX::Graphics
