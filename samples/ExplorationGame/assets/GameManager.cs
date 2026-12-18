using MuDX.Scripting;

// ゲーム進行の管理: クリスタルの取得数を数え、スコア表示とゴールの有効化を行う。
public class GameManager : ScriptBehaviour
{
    public const int TotalCrystals = 5;

    public static int CrystalsCollected { get; private set; }
    public static bool IsComplete => CrystalsCollected >= TotalCrystals;

    public override void OnStart()
    {
        CrystalsCollected = 0;
        UpdateScoreText();
    }

    public static void AddCrystal()
    {
        // 総数を超えて数えない（表示が「6 / 5」になるのを防ぐ）。
        if (CrystalsCollected >= TotalCrystals)
        {
            return;
        }
        CrystalsCollected++;
        UpdateScoreText();
        if (IsComplete)
        {
            Entity message = Entity.Find("Message");
            if (message != null)
            {
                message.UiText = "ゴールが開いた！北の祠へ行こう";
            }
            Entity goal = Entity.Find("Goal");
            if (goal != null)
            {
                // ゴールを金色に光らせ、パーティクルを出す。
                goal.SetColor(1.0f, 0.85f, 0.3f, 1.0f);
                goal.SetParticleEmission(true);
            }
            Debug.Log("All crystals collected! Goal is open.");
        }
    }

    private static void UpdateScoreText()
    {
        Entity score = Entity.Find("Score");
        if (score != null)
        {
            score.UiText = "Crystal: " + CrystalsCollected + " / " + TotalCrystals;
        }
    }
}
