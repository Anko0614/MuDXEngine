namespace MuDX.Scripting;

/// <summary>
/// スクリプトの基底クラス。エンティティに付けるスクリプトはこのクラスを継承する。
/// クラス名はファイル名と一致させること（例: PlayerMove.cs に class PlayerMove）。
/// </summary>
public abstract class ScriptBehaviour
{
    /// <summary>このスクリプトが付いているエンティティ。</summary>
    public Entity Entity { get; internal set; } = null!;

    /// <summary>エンティティ名のショートカット。</summary>
    public string Name => Entity.Name;

    /// <summary>Play開始時に1回だけ呼ばれる。</summary>
    public virtual void OnStart()
    {
    }

    /// <summary>毎ステップ（固定60Hz）呼ばれる。deltaTime は経過秒数。</summary>
    public virtual void OnUpdate(float deltaTime)
    {
    }

    /// <summary>トリガーでないコライダに当たった瞬間に呼ばれる。</summary>
    public virtual void OnCollision(Entity other)
    {
    }

    /// <summary>トリガーに触れた瞬間に呼ばれる。</summary>
    public virtual void OnTrigger(Entity other)
    {
    }

    /// <summary>
    /// 画面固定UIのボタンがクリックされたときに呼ばれる（全スクリプトへ通知）。
    /// button.Name でどのボタンかを判定する。
    /// </summary>
    public virtual void OnUiButtonClick(Entity button)
    {
    }
}
