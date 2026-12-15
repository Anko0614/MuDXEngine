namespace MuDX.Scripting;

/// <summary>シーンの切り替え。</summary>
public static class Scene
{
    /// <summary>
    /// 指定したシーンファイルへ遷移する（プロジェクトフォルダ基準の相対パス）。
    /// 例: Scene.Load("scenes/game.json")
    /// 遷移は現在のステップ終了後に行われ、新しいシーンの OnStart から始まる。
    /// </summary>
    public static void Load(string path)
    {
        Native.LoadScene(path);
    }

    /// <summary>現在のシーンを読み直す（リスタート用）。</summary>
    public static void Reload()
    {
        Native.LoadScene(string.Empty);
    }
}
