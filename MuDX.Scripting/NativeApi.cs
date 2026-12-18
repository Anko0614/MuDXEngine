using System.Runtime.InteropServices;
using System.Text;

namespace MuDX.Scripting;

/// <summary>ネイティブ側とやり取りする3次元ベクトル（C++側の構造体とレイアウト一致）。</summary>
[StructLayout(LayoutKind.Sequential)]
internal struct NativeVec3
{
    public float X;
    public float Y;
    public float Z;
}

/// <summary>
/// ネイティブエンジンが公開する関数テーブル。
/// C++側の ScriptSystem が同じレイアウトの構造体を渡してくる。
/// 文字列はすべて UTF-8 の null 終端。
/// </summary>
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeApiTable
{
    public delegate* unmanaged[Cdecl]<byte*, void> Log;
    public delegate* unmanaged[Cdecl]<byte*, void> LogError;
    // エンティティ名を書き込む。戻り値は書き込んだバイト数（終端除く）。存在しない場合は -1。
    public delegate* unmanaged[Cdecl]<uint, byte*, int, int> GetEntityName;
    public delegate* unmanaged[Cdecl]<byte*, uint> FindEntity;
    public delegate* unmanaged[Cdecl]<byte*, uint> CreateEntity;
    public delegate* unmanaged[Cdecl]<uint, void> DestroyEntity;
    public delegate* unmanaged[Cdecl]<uint, NativeVec3> GetPosition;
    public delegate* unmanaged[Cdecl]<uint, NativeVec3, void> SetPosition;
    public delegate* unmanaged[Cdecl]<uint, NativeVec3> GetRotation; // 度
    public delegate* unmanaged[Cdecl]<uint, NativeVec3, void> SetRotation;
    public delegate* unmanaged[Cdecl]<uint, NativeVec3> GetScale;
    public delegate* unmanaged[Cdecl]<uint, NativeVec3, void> SetScale;
    public delegate* unmanaged[Cdecl]<uint, float, float, float, float, void> SetColor;
    public delegate* unmanaged[Cdecl]<uint, NativeVec3> GetVelocity;
    public delegate* unmanaged[Cdecl]<uint, NativeVec3, void> SetVelocity;
    public delegate* unmanaged[Cdecl]<int, int> IsKeyDown;
    public delegate* unmanaged[Cdecl]<int, int> IsKeyPressed;
    public delegate* unmanaged[Cdecl]<int, int> IsMouseDown;
    // シーン遷移要求（空文字列は現在のシーンの再読み込み）。
    public delegate* unmanaged[Cdecl]<byte*, void> LoadScene;
    public delegate* unmanaged[Cdecl]<uint, byte*, void> SetText;
    public delegate* unmanaged[Cdecl]<uint, byte*> GetText;
    public delegate* unmanaged[Cdecl]<byte*, float, int, float, void> PlaySound;
    public delegate* unmanaged[Cdecl]<void> StopAllSounds;
    public delegate* unmanaged[Cdecl]<float, void> SetMasterVolume;
    public delegate* unmanaged[Cdecl]<uint, int, void> EmitParticles;
    public delegate* unmanaged[Cdecl]<uint, int, void> SetParticleEmission;
    public delegate* unmanaged[Cdecl]<uint, byte*, float, void> SetBlendShape;
    public delegate* unmanaged[Cdecl]<uint, byte*, float> GetBlendShape;
    public delegate* unmanaged[Cdecl]<uint, byte*, void> PlayAnimation;
    public delegate* unmanaged[Cdecl]<uint, void> StopAnimation;
    public delegate* unmanaged[Cdecl]<uint, int> IsAnimationPlaying;
    public delegate* unmanaged[Cdecl]<uint, byte*, float, void> SetAnimatorFloat;
    public delegate* unmanaged[Cdecl]<uint, byte*, int, void> SetAnimatorBool;
    public delegate* unmanaged[Cdecl]<uint, byte*, void> SetAnimatorTrigger;
    public delegate* unmanaged[Cdecl]<uint, byte*, float> GetAnimatorFloat;
    public delegate* unmanaged[Cdecl]<uint, byte*, int> GetAnimatorBool;
    // 現在のステート名を書き込む。戻り値は書き込んだバイト数（終端除く）。無ければ -1。
    public delegate* unmanaged[Cdecl]<uint, byte*, int, int> GetCurrentAnimationState;
    public delegate* unmanaged[Cdecl]<uint, byte*, void> PlayAnimationState;
    public delegate* unmanaged[Cdecl]<uint, int, void> SetSpringEnabled;
    public delegate* unmanaged[Cdecl]<uint, int> GetSpringEnabled;
    public delegate* unmanaged[Cdecl]<uint, byte*, void> SetLookAtTarget;
    public delegate* unmanaged[Cdecl]<uint, void> ClearLookAtTarget;
    public delegate* unmanaged[Cdecl]<uint, float, void> SetLookAtWeight;
    public delegate* unmanaged[Cdecl]<uint, float> GetLookAtWeight;
    public delegate* unmanaged[Cdecl]<uint, int, void> SetFootIkEnabled;
    public delegate* unmanaged[Cdecl]<uint, int> GetFootIkEnabled;
    public delegate* unmanaged[Cdecl]<uint, byte*, float, void> SetIkChainWeight;
    public delegate* unmanaged[Cdecl]<uint, byte*, float> GetIkChainWeight;
    public delegate* unmanaged[Cdecl]<uint, int, void> SetRootMotionMode;
    public delegate* unmanaged[Cdecl]<uint, int> GetRootMotionMode;
    public delegate* unmanaged[Cdecl]<uint, float, void> SetLookAtSmoothTime;
    public delegate* unmanaged[Cdecl]<uint, float> GetLookAtSmoothTime;
    public delegate* unmanaged[Cdecl]<float> GetMouseDeltaX;
    public delegate* unmanaged[Cdecl]<float> GetMouseDeltaY;
    public delegate* unmanaged[Cdecl]<float, float, float, float, float, float, float, uint, float> RaycastDistance;
    // 発生源付きログ（level: 0=Info, 1=Warning, 2=Error）。診断・例外のエラージャンプ用。
    public delegate* unmanaged[Cdecl]<byte*, byte*, int, int, int, void> LogWithSource;
    // 画面固定UI（末尾追加。C++側 ScriptSystem.cpp と順序一致させること）。
    public delegate* unmanaged[Cdecl]<uint, byte*, void> SetUiText;
    public delegate* unmanaged[Cdecl]<uint, byte*> GetUiText;
    public delegate* unmanaged[Cdecl]<uint, int, void> SetUiVisible;
    public delegate* unmanaged[Cdecl]<uint, int> GetUiVisible;
    // ボタンの見た目状態（0=通常、1=ホバー、2=押下）。
    public delegate* unmanaged[Cdecl]<uint, int> GetUiButtonState;
}

/// <summary>ネイティブAPIへのアクセス口。Host.Initialize でテーブルを受け取る。</summary>
internal static unsafe class Native
{
    private static NativeApiTable* _api;

    public static bool IsReady => _api != null;

    public static void Initialize(NativeApiTable* api)
    {
        _api = api;
    }

    public static void Log(string message)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes(message + "\0");
        fixed (byte* p = buffer)
        {
            _api->Log(p);
        }
    }

    public static void LogError(string message)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes(message + "\0");
        fixed (byte* p = buffer)
        {
            _api->LogError(p);
        }
    }

    /// <summary>発生源（ファイル・行・列）付きでログを出す。level: 0=Info, 1=Warning, 2=Error。</summary>
    public static void LogWithSource(string message, string? sourcePath, int line, int column, int level)
    {
        if (_api == null) return;
        byte[] messageBuffer = Encoding.UTF8.GetBytes(message + "\0");
        byte[] pathBuffer = Encoding.UTF8.GetBytes((sourcePath ?? "") + "\0");
        fixed (byte* messagePtr = messageBuffer)
        fixed (byte* pathPtr = pathBuffer)
        {
            _api->LogWithSource(messagePtr, pathPtr, line, column, level);
        }
    }

    public static string? GetEntityName(uint id)
    {
        if (_api == null) return null;
        Span<byte> buffer = stackalloc byte[256];
        fixed (byte* p = buffer)
        {
            int length = _api->GetEntityName(id, p, buffer.Length);
            if (length < 0) return null;
            return Encoding.UTF8.GetString(buffer[..length]);
        }
    }

    public static uint FindEntity(string name)
    {
        if (_api == null) return 0;
        byte[] buffer = Encoding.UTF8.GetBytes(name + "\0");
        fixed (byte* p = buffer)
        {
            return _api->FindEntity(p);
        }
    }

    public static uint CreateEntity(string name)
    {
        if (_api == null) return 0;
        byte[] buffer = Encoding.UTF8.GetBytes(name + "\0");
        fixed (byte* p = buffer)
        {
            return _api->CreateEntity(p);
        }
    }

    public static void DestroyEntity(uint id)
    {
        if (_api != null) _api->DestroyEntity(id);
    }

    public static NativeVec3 GetPosition(uint id) => _api != null ? _api->GetPosition(id) : default;
    public static void SetPosition(uint id, NativeVec3 value) { if (_api != null) _api->SetPosition(id, value); }
    public static NativeVec3 GetRotation(uint id) => _api != null ? _api->GetRotation(id) : default;
    public static void SetRotation(uint id, NativeVec3 value) { if (_api != null) _api->SetRotation(id, value); }
    public static NativeVec3 GetScale(uint id) => _api != null ? _api->GetScale(id) : default;
    public static void SetScale(uint id, NativeVec3 value) { if (_api != null) _api->SetScale(id, value); }

    public static void SetColor(uint id, float r, float g, float b, float a)
    {
        if (_api != null) _api->SetColor(id, r, g, b, a);
    }

    public static NativeVec3 GetVelocity(uint id) => _api != null ? _api->GetVelocity(id) : default;
    public static void SetVelocity(uint id, NativeVec3 value) { if (_api != null) _api->SetVelocity(id, value); }

    public static bool IsKeyDown(int code) => _api != null && _api->IsKeyDown(code) != 0;
    public static bool IsKeyPressed(int code) => _api != null && _api->IsKeyPressed(code) != 0;
    public static bool IsMouseDown(int code) => _api != null && _api->IsMouseDown(code) != 0;

    public static void LoadScene(string path)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes(path + "\0");
        fixed (byte* p = buffer)
        {
            _api->LoadScene(p);
        }
    }

    public static void SetText(uint id, string text)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes(text + "\0");
        fixed (byte* p = buffer)
        {
            _api->SetText(id, p);
        }
    }

    public static string GetText(uint id)
    {
        if (_api == null) return string.Empty;
        byte* p = _api->GetText(id);
        return p == null ? string.Empty : Marshal.PtrToStringUTF8((IntPtr)p) ?? string.Empty;
    }

    public static void PlaySound(string path, float volume, bool loop, float pitch)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes(path + "\0");
        fixed (byte* p = buffer)
        {
            _api->PlaySound(p, volume, loop ? 1 : 0, pitch);
        }
    }

    public static void StopAllSounds()
    {
        if (_api == null) return;
        _api->StopAllSounds();
    }

    public static void SetMasterVolume(float volume)
    {
        if (_api == null) return;
        _api->SetMasterVolume(volume);
    }

    public static void EmitParticles(uint id, int count)
    {
        if (_api == null) return;
        _api->EmitParticles(id, count);
    }

    public static void SetParticleEmission(uint id, bool enabled)
    {
        if (_api == null) return;
        _api->SetParticleEmission(id, enabled ? 1 : 0);
    }

    public static void SetBlendShape(uint id, string name, float weight)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes(name + "\0");
        fixed (byte* p = buffer)
        {
            _api->SetBlendShape(id, p, weight);
        }
    }

    public static void PlayAnimation(uint id, string clipName)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes((clipName ?? "") + "\0");
        fixed (byte* p = buffer)
        {
            _api->PlayAnimation(id, p);
        }
    }

    public static void StopAnimation(uint id)
    {
        if (_api == null) return;
        _api->StopAnimation(id);
    }

    public static bool IsAnimationPlaying(uint id)
    {
        if (_api == null) return false;
        return _api->IsAnimationPlaying(id) != 0;
    }

    public static void SetAnimatorFloat(uint id, string name, float value)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes(name + "\0");
        fixed (byte* p = buffer)
        {
            _api->SetAnimatorFloat(id, p, value);
        }
    }

    public static void SetAnimatorBool(uint id, string name, bool value)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes(name + "\0");
        fixed (byte* p = buffer)
        {
            _api->SetAnimatorBool(id, p, value ? 1 : 0);
        }
    }

    public static void SetAnimatorTrigger(uint id, string name)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes(name + "\0");
        fixed (byte* p = buffer)
        {
            _api->SetAnimatorTrigger(id, p);
        }
    }

    public static float GetAnimatorFloat(uint id, string name)
    {
        if (_api == null) return 0f;
        byte[] buffer = Encoding.UTF8.GetBytes(name + "\0");
        fixed (byte* p = buffer)
        {
            return _api->GetAnimatorFloat(id, p);
        }
    }

    public static bool GetAnimatorBool(uint id, string name)
    {
        if (_api == null) return false;
        byte[] buffer = Encoding.UTF8.GetBytes(name + "\0");
        fixed (byte* p = buffer)
        {
            return _api->GetAnimatorBool(id, p) != 0;
        }
    }

    public static string GetCurrentAnimationState(uint id)
    {
        if (_api == null) return string.Empty;
        Span<byte> buffer = stackalloc byte[256];
        fixed (byte* p = buffer)
        {
            int length = _api->GetCurrentAnimationState(id, p, buffer.Length);
            if (length < 0) return string.Empty;
            return Encoding.UTF8.GetString(buffer[..length]);
        }
    }

    public static void PlayAnimationState(uint id, string stateName)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes((stateName ?? "") + "\0");
        fixed (byte* p = buffer)
        {
            _api->PlayAnimationState(id, p);
        }
    }

    public static void SetSpringEnabled(uint id, bool enabled)
    {
        if (_api == null) return;
        _api->SetSpringEnabled(id, enabled ? 1 : 0);
    }

    public static bool GetSpringEnabled(uint id)
    {
        if (_api == null) return false;
        return _api->GetSpringEnabled(id) != 0;
    }

    public static void SetLookAtTarget(uint id, string entityName)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes((entityName ?? "") + "\0");
        fixed (byte* p = buffer)
        {
            _api->SetLookAtTarget(id, p);
        }
    }

    public static void ClearLookAtTarget(uint id)
    {
        if (_api != null) _api->ClearLookAtTarget(id);
    }

    public static void SetLookAtWeight(uint id, float weight)
    {
        if (_api != null) _api->SetLookAtWeight(id, weight);
    }

    public static float GetLookAtWeight(uint id) => _api != null ? _api->GetLookAtWeight(id) : 1f;

    public static void SetFootIkEnabled(uint id, bool enabled)
    {
        if (_api != null) _api->SetFootIkEnabled(id, enabled ? 1 : 0);
    }

    public static bool GetFootIkEnabled(uint id)
    {
        if (_api == null) return false;
        return _api->GetFootIkEnabled(id) != 0;
    }

    public static void SetIkChainWeight(uint id, string rootBoneName, float weight)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes(rootBoneName + "\0");
        fixed (byte* p = buffer)
        {
            _api->SetIkChainWeight(id, p, weight);
        }
    }

    public static float GetIkChainWeight(uint id, string rootBoneName)
    {
        if (_api == null) return 0f;
        byte[] buffer = Encoding.UTF8.GetBytes(rootBoneName + "\0");
        fixed (byte* p = buffer)
        {
            return _api->GetIkChainWeight(id, p);
        }
    }

    public static void SetRootMotionMode(uint id, int mode)
    {
        if (_api == null) return;
        _api->SetRootMotionMode(id, mode);
    }

    public static int GetRootMotionMode(uint id)
    {
        if (_api == null) return 0;
        return _api->GetRootMotionMode(id);
    }

    public static void SetLookAtSmoothTime(uint id, float smoothTime)
    {
        if (_api == null) return;
        _api->SetLookAtSmoothTime(id, smoothTime);
    }

    public static float GetLookAtSmoothTime(uint id)
    {
        if (_api == null) return 0.15f;
        return _api->GetLookAtSmoothTime(id);
    }

    public static float GetMouseDeltaX() => _api != null ? _api->GetMouseDeltaX() : 0f;
    public static float GetMouseDeltaY() => _api != null ? _api->GetMouseDeltaY() : 0f;

    public static float RaycastDistance(float ox, float oy, float oz,
        float dx, float dy, float dz, float maxDistance, uint excludeEntityId)
    {
        if (_api == null) return -1f;
        return _api->RaycastDistance(ox, oy, oz, dx, dy, dz, maxDistance, excludeEntityId);
    }

    public static float GetBlendShape(uint id, string name)
    {
        if (_api == null) return 0f;
        byte[] buffer = Encoding.UTF8.GetBytes(name + "\0");
        fixed (byte* p = buffer)
        {
            return _api->GetBlendShape(id, p);
        }
    }

    public static void SetUiText(uint id, string text)
    {
        if (_api == null) return;
        byte[] buffer = Encoding.UTF8.GetBytes(text + "\0");
        fixed (byte* p = buffer)
        {
            _api->SetUiText(id, p);
        }
    }

    public static string GetUiText(uint id)
    {
        if (_api == null) return string.Empty;
        byte* p = _api->GetUiText(id);
        return p == null ? string.Empty : Marshal.PtrToStringUTF8((IntPtr)p) ?? string.Empty;
    }

    public static void SetUiVisible(uint id, bool visible)
    {
        if (_api != null) _api->SetUiVisible(id, visible ? 1 : 0);
    }

    public static bool GetUiVisible(uint id) => _api != null && _api->GetUiVisible(id) != 0;

    public static int GetUiButtonState(uint id) => _api != null ? _api->GetUiButtonState(id) : 0;

    public static string FromUtf8(byte* text)
    {
        return text == null ? string.Empty : Marshal.PtrToStringUTF8((IntPtr)text) ?? string.Empty;
    }
}
