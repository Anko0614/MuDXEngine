using MuDX.Scripting;

// クリスタル: 回転し、プレイヤーが触れたら取得される。
public class Crystal : ScriptBehaviour
{
    private bool _taken;

    public override void OnUpdate(float deltaTime)
    {
        Entity.Rotate(0, 120 * deltaTime, 0);
    }

    public override void OnTrigger(Entity other)
    {
        if (_taken || other.Name != "Player")
        {
            return;
        }
        _taken = true;
        Audio.Play("assets/collect.wav");
        Entity sparkle = Entity.Find("Sparkle");
        if (sparkle != null)
        {
            sparkle.Position = Entity.Position;
            sparkle.EmitParticles(30);
        }
        GameManager.AddCrystal();
        Debug.Log("Crystal collected! " + GameManager.CrystalsCollected + " / " + GameManager.TotalCrystals);
        Entity.Destroy();
    }
}
