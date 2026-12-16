using MuDX.Scripting;

// ゴール: クリスタルを全て集めた状態で触れるとクリアシーンへ遷移する。
public class Goal : ScriptBehaviour
{
    public override void OnTrigger(Entity other)
    {
        if (other.Name != "Player" || !GameManager.IsComplete)
        {
            return;
        }
        Audio.Play("assets/clear.wav");
        Debug.Log("Goal reached!");
        Scene.Load("scenes/clear.json");
    }
}
