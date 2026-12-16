using MuDX.Scripting;

// ルートモーションのサンプル。歩行モーションの移動をエンティティへ適用し、
// モーションの足運びに合わせてキャラクターが進みます。
// その場で再生したい場合は InPlace に切り替えます。
public class RootMotion : ScriptBehaviour
{
    public override void OnStart()
    {
        // モーションの水平移動をエンティティへ適用する。
        Entity.RootMotionMode = RootMotionMode.ApplyToEntity;
    }

    public override void OnUpdate(float deltaTime)
    {
        // Spaceキーでその場再生とルートモーションを切り替える。
        if (Input.GetKeyDown(KeyCode.Space))
        {
            Entity.RootMotionMode = Entity.RootMotionMode == RootMotionMode.InPlace
                ? RootMotionMode.ApplyToEntity
                : RootMotionMode.InPlace;
        }
    }
}
