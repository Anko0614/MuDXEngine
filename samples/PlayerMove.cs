using MuDX.Scripting;

// プレイヤー移動のサンプルスクリプト。
// 使い方: エンティティに Collider + Rigidbody + このスクリプトを付け、
// 地面にも Collider を付けて Play する。
// WASD: 移動 / Space: ジャンプ
public class PlayerMove : ScriptBehaviour
{
    private const float Speed = 5.0f;
    private const float JumpPower = 6.5f;

    public override void OnStart()
    {
        Debug.Log(Name + " ready");
    }

    public override void OnUpdate(float deltaTime)
    {
        float mx = 0.0f;
        float mz = 0.0f;
        if (Input.GetKey(KeyCode.W)) mz += 1.0f;
        if (Input.GetKey(KeyCode.S)) mz -= 1.0f;
        if (Input.GetKey(KeyCode.D)) mx += 1.0f;
        if (Input.GetKey(KeyCode.A)) mx -= 1.0f;

        var velocity = Entity.Velocity;
        Entity.Velocity = new System.Numerics.Vector3(mx * Speed, velocity.Y, mz * Speed);
        if (Input.GetKeyDown(KeyCode.Space))
        {
            Entity.Velocity = new System.Numerics.Vector3(mx * Speed, JumpPower, mz * Speed);
        }
    }
}
