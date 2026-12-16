#!/usr/bin/env python3
"""探索ゲーム用の効果音とBGMを生成する（WAVはバイナリのため生成スクリプト形式）。

使い方: python3 make_sounds.py
assets/ に collect.wav / jump.wav / clear.wav / bgm.wav を出力する。
"""
import math
import struct
import wave
from pathlib import Path

SAMPLE_RATE = 22050
OUT = Path(__file__).parent / "assets"


def write_wav(name, samples):
    OUT.mkdir(parents=True, exist_ok=True)
    with wave.open(str(OUT / name), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SAMPLE_RATE)
        frames = b"".join(
            struct.pack("<h", max(-32767, min(32767, int(s * 32767))))
            for s in samples
        )
        w.writeframes(frames)
    print("wrote", OUT / name)


def tone(freq, duration, volume=0.5, slide_to=None):
    n = int(SAMPLE_RATE * duration)
    out = []
    for i in range(n):
        t = i / SAMPLE_RATE
        f = freq if slide_to is None else freq + (slide_to - freq) * (i / n)
        env = 1.0 - (i / n) * 0.6
        out.append(math.sin(2 * math.pi * f * t) * volume * env)
    return out


def mix(*tracks):
    n = max(len(t) for t in tracks)
    out = [0.0] * n
    for t in tracks:
        for i, s in enumerate(t):
            out[i] += s
    peak = max(1e-6, max(abs(s) for s in out))
    if peak > 0.95:
        out = [s * 0.95 / peak for s in out]
    return out


def sequence(notes):
    out = []
    for freq, dur in notes:
        out.extend(tone(freq, dur, 0.45))
    return out


# クリスタル取得音: 高い2音
write_wav("collect.wav", sequence([(1318.5, 0.09), (1760.0, 0.16)]))
# ジャンプ音: 上昇スイープ
write_wav("jump.wav", tone(300, 0.18, 0.4, slide_to=700))
# クリア音: アルペジオ
write_wav("clear.wav", sequence([(523.25, 0.12), (659.25, 0.12), (783.99, 0.12), (1046.5, 0.3)]))
# BGM: ゆったりしたループ（コード進行 C - Am - F - G）
bgm_notes = []
chords = [(261.63, 329.63, 392.0), (220.0, 261.63, 329.63),
          (174.61, 220.0, 261.63), (196.0, 246.94, 293.66)]
for chord in chords:
    for _ in range(2):
        bgm_notes.append(mix(*[tone(f, 1.0, 0.16) for f in chord]))
bgm = []
for part in bgm_notes:
    bgm.extend(part)
write_wav("bgm.wav", bgm)
