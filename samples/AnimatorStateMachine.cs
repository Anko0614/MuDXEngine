using MuDX.Scripting;

/// <summary>
/// アニメーションステートマシンの操作サンプル。
/// Animator に "Idle" / "Dance" などのステートと、Floatパラメータ "energy"、
/// Triggerパラメータ "jump" を用意しておくと、キー入力で遷移を起こせる。
/// </summary>
public class AnimatorStateMachine : ScriptBehaviour
{
    public override void OnUpdate(float deltaTime)
    {
        // Wキーで energy を上げて遷移条件（Greater）を満たす。
        float energy = Input.GetKey(KeyCode.W) ? 1.0f : 0.0f;
        Entity.SetAnimatorFloat("energy", energy);

        // Spaceでトリガー遷移。
        if (Input.GetKeyDown(KeyCode.Space))
        {
            Entity.SetAnimatorTrigger("jump");
        }

        // 現在のステート名をログに出す（デバッグ用）。
        if (Input.GetKeyDown(KeyCode.Enter))
        {
            Debug.Log("Current state: " + Entity.CurrentAnimationState);
        }
    }
}
