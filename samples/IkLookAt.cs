using MuDX.Scripting;

// IKのサンプル。キャラクターが「Player」エンティティを目で追い、
// 足IKで地面に接地します。AnimatorのIK設定（配分や最大角）は
// エディタ側の値をそのまま使い、対象と有効化だけをスクリプトで行います。
public class IkLookAt : ScriptBehaviour
{
    public override void OnStart()
    {
        Entity.SetLookAtTarget("Player");
        Entity.LookAtWeight = 1.0f;
        Entity.FootIkEnabled = true;
    }

    public override void OnUpdate(float deltaTime)
    {
        // Spaceキーで視線追従を切り替える。
        if (Input.GetKeyDown(KeyCode.Space))
        {
            Entity.LookAtWeight = Entity.LookAtWeight > 0.5f ? 0.0f : 1.0f;
        }
    }
}
