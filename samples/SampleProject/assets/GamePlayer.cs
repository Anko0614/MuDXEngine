using System.Numerics;
using MuDX.Scripting;

// プレイヤー移動: WASDで移動、Spaceでジャンプ（接地中のみ）。
public class GamePlayer : ScriptBehaviour
{
    private bool _grounded;

    public override void OnUpdate(float deltaTime)
    {
        float speed = 4.0f;
        Vector3 velocity = Entity.Velocity;
        velocity.X = 0;
        velocity.Z = 0;
        if (Input.GetKey(KeyCode.W)) velocity.Z += speed;
        if (Input.GetKey(KeyCode.S)) velocity.Z -= speed;
        if (Input.GetKey(KeyCode.A)) velocity.X -= speed;
        if (Input.GetKey(KeyCode.D)) velocity.X += speed;

        // 落下中は接地を外す（崖から落ちた場合など）。
        if (velocity.Y < -1.0f)
        {
            _grounded = false;
        }
        if (_grounded && Input.GetKeyDown(KeyCode.Space))
        {
            Audio.Play("assets/jump.wav");
            velocity.Y = 6.0f;
            _grounded = false;
        }
        Entity.Velocity = velocity;
    }

    public override void OnCollision(Entity other)
    {
        _grounded = true;
    }
}
