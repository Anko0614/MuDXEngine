namespace MuDX.Scripting;

/// <summary>エディタのConsoleパネル（ログ）への出力。</summary>
public static class Debug
{
    /// <summary>通常ログを出す。</summary>
    public static void Log(object? message)
    {
        Native.Log("Script: " + (message?.ToString() ?? "null"));
    }

    /// <summary>エラーログを出す。</summary>
    public static void LogError(object? message)
    {
        Native.LogError("Script: " + (message?.ToString() ?? "null"));
    }
}
