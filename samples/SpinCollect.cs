using MuDX.Scripting;

// 回転するコインのサンプルスクリプト。
// 使い方: コイン用エンティティに Trigger の Collider とこのスクリプトを付ける。
// プレイヤーが触れると消えてログが出る。
public class SpinCollect : ScriptBehaviour
{
    public override void OnUpdate(float deltaTime)
    {
        Entity.Rotate(0, 120 * deltaTime, 0);
    }

    public override void OnTrigger(Entity other)
    {
        Debug.Log("Collected by " + other.Name);
        Entity.Destroy();
    }
}
