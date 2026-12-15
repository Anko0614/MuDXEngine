namespace MuDX.Scripting;

/// <summary>音声再生。パスはプロジェクト基準の相対パス（WAV/MP3/OGG）。</summary>
public static class Audio
{
    /// <summary>音声を再生する。loop が true なら止めるまで繰り返す。</summary>
    public static void Play(string path, float volume = 1.0f, bool loop = false, float pitch = 1.0f)
        => Native.PlaySound(path, volume, loop, pitch);

    /// <summary>再生中の音声をすべて止める。</summary>
    public static void StopAll() => Native.StopAllSounds();

    /// <summary>全体の音量（0で無音、既定1）。</summary>
    public static void SetMasterVolume(float volume) => Native.SetMasterVolume(volume);
}
