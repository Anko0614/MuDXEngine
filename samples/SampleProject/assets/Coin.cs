using MuDX.Scripting;

// コイン: 回転し、プレイヤーが触れたらクリアシーンへ遷移する。
public class Coin : ScriptBehaviour
{
    public override void OnUpdate(float deltaTime)
    {
        Entity.Rotate(0, 180 * deltaTime, 0);
    }

    public override void OnTrigger(Entity other)
    {
        Debug.Log("Coin collected!");
        Scene.Load("scenes/clear.json");
    }
}
