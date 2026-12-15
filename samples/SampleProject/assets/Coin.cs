using MuDX.Scripting;

// コイン: 回転し、プレイヤーが触れたらスコアを増やす。2個取るとクリアシーンへ。
public class Coin : ScriptBehaviour
{
    private static int _score;

    public override void OnStart()
    {
        _score = 0;
    }

    public override void OnUpdate(float deltaTime)
    {
        Entity.Rotate(0, 180 * deltaTime, 0);
    }

    public override void OnTrigger(Entity other)
    {
        _score++;
        Entity score = Entity.Find("Score");
        if (score != null)
        {
            score.Text = "Coins: " + _score + " / 2";
        }
        Audio.Play("assets/coin.wav");
        Entity sparkle = Entity.Find("Sparkle");
        if (sparkle != null)
        {
            sparkle.Position = Entity.Position;
            sparkle.EmitParticles(30);
        }
        Debug.Log("Coin collected! Score: " + _score);
        Entity.Destroy();
        if (_score >= 2)
        {
            Scene.Load("scenes/clear.json");
        }
    }
}
