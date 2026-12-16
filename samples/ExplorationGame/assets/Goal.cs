using System.Numerics;
using MuDX.Scripting;

// ゴール: クリスタルを全て集めた状態で触れるとクリアシーンへ遷移する。
public class Goal : ScriptBehaviour
{
    // トリガー球（半径0.7、中心オフセット+0.3）とプレイヤーの接触範囲に合わせた判定距離。
    private const float ClearDistance = 0.9f;

    private bool _cleared;

    public override void OnTrigger(Entity other)
    {
        if (other.Name == "Player")
        {
            TryClear();
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        // トリガーは「触れ始めた瞬間」しか通知されないため、未完了のまま
        // ゴールに触れて立ち続け、後から完了した場合に取りこぼす。
        // 完了後は毎ステップ距離でも判定し、取りこぼしをなくす。
        TryClear();
    }

    private void TryClear()
    {
        if (_cleared || !GameManager.IsComplete)
        {
            return;
        }
        Entity player = Entity.Find("Player");
        if (player == null)
        {
            return;
        }
        Vector3 goalCenter = Entity.Position + new Vector3(0, 0.3f, 0);
        Vector3 playerCenter = player.Position + new Vector3(0, 0.4f, 0);
        if (Vector3.DistanceSquared(goalCenter, playerCenter) >
            ClearDistance * ClearDistance)
        {
            return;
        }
        _cleared = true;
        Audio.Play("assets/clear.wav");
        Debug.Log("Goal reached!");
        Scene.Load("scenes/clear.json");
    }
}
