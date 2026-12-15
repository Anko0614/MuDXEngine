# サンプルプロジェクト用の効果音とBGM（WAV）を生成するスクリプト。
# 使い方: python make_sample_sounds.py（assets/ に coin.wav / jump.wav / bgm.wav を出力）
import math
import struct
import wave
from pathlib import Path

SAMPLE_RATE = 44100
OUT = Path(__file__).parent / "assets"


def write_wav(name, samples):
    OUT.mkdir(exist_ok=True)
    with wave.open(str(OUT / name), "wb") as wav:
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(SAMPLE_RATE)
        frames = b"".join(
            struct.pack("<h", max(-32767, min(32767, int(s * 32767)))) for s in samples
        )
        wav.writeframes(frames)
    print("wrote", name)


def tone(freq_start, freq_end, duration, volume=0.5):
    count = int(SAMPLE_RATE * duration)
    samples = []
    phase = 0.0
    for i in range(count):
        t = i / count
        freq = freq_start + (freq_end - freq_start) * t
        phase += 2 * math.pi * freq / SAMPLE_RATE
        envelope = 1.0 - t
        samples.append(math.sin(phase) * volume * envelope)
    return samples


# コイン取得: 高音のピコーン
write_wav("coin.wav", tone(988, 1319, 0.15, 0.4))
# ジャンプ: 上昇音
write_wav("jump.wav", tone(300, 700, 0.2, 0.35))

# BGM: 明るいアルペジオのループ（4小節）
notes = [523.25, 659.25, 783.99, 1046.5, 783.99, 659.25, 523.25, 659.25]
bgm = []
for rep in range(2):
    for freq in notes:
        bgm.extend(tone(freq, freq, 0.25, 0.22))
write_wav("bgm.wav", bgm)
