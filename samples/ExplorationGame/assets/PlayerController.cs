using System;
using System.Numerics;
using MuDX.Scripting;

// プレイヤー操作: カメラ相対WASD移動、Shiftダッシュ、Spaceジャンプ。
// 移動速度をAnimatorのSpeedパラメータへ渡し、Idle/Walk/Runを切り替える。
public class PlayerController : ScriptBehaviour
{
    private const float WalkSpeed = 0.75f;  // 歩行モーションの自然な速度に合わせる
    private const float DashSpeed = 1.35f;
    private const float JumpVelocity = 3.2f;
    private const float TurnSpeed = 540.0f; // 度/秒

    private Vector3 _startPosition;
    private float _facingYaw; // 度。モデルの正面は-Z。

    public override void OnStart()
    {
        _startPosition = Entity.Position;
        _facingYaw = 180.0f; // +Z（フィールドの奥）を向く
        Entity.SetAnimatorFloat("Speed", 0.0f);
    }

    public override void OnUpdate(float deltaTime)
    {
        // カメラの向きから移動方向を作る。
        float yaw = CameraController.YawDegrees * MathF.PI / 180.0f;
        Vector3 camForward = new Vector3(-MathF.Sin(yaw), 0, MathF.Cos(yaw));
        Vector3 camRight = new Vector3(MathF.Cos(yaw), 0, MathF.Sin(yaw));

        Vector3 move = Vector3.Zero;
        if (Input.GetKey(KeyCode.W)) move += camForward;
        if (Input.GetKey(KeyCode.S)) move -= camForward;
        if (Input.GetKey(KeyCode.D)) move += camRight;
        if (Input.GetKey(KeyCode.A)) move -= camRight;

        bool dash = Input.GetKey(KeyCode.Shift);
        float speed = dash ? DashSpeed : WalkSpeed;
        Vector3 velocity = Entity.Velocity;
        float horizontalSpeed = 0.0f;
        if (move.LengthSquared() > 0.001f)
        {
            move = Vector3.Normalize(move);
            velocity.X = move.X * speed;
            velocity.Z = move.Z * speed;
            horizontalSpeed = speed;

            // 移動方向へ滑らかに向く（正面-Zのモデル向けにyawを計算する）。
            float targetYaw = MathF.Atan2(move.X, -move.Z) * 180.0f / MathF.PI;
            float diff = WrapAngle(targetYaw - _facingYaw);
            float maxTurn = TurnSpeed * deltaTime;
            _facingYaw += Math.Clamp(diff, -maxTurn, maxTurn);
        }
        else
        {
            velocity.X = 0;
            velocity.Z = 0;
        }
        Entity.Rotation = new Vector3(0, _facingYaw, 0);

        // 接地判定: 足元から下へ短いレイを飛ばす。
        bool grounded = Physics.TryRaycast(
            Entity.Position + new Vector3(0, 0.1f, 0),
            new Vector3(0, -1, 0), 0.2f, out _, Entity);
        if (grounded && Input.GetKeyDown(KeyCode.Space))
        {
            Audio.Play("assets/jump.wav");
            velocity.Y = JumpVelocity;
        }
        Entity.Velocity = velocity;

        // アニメーションの速度パラメータへ反映する。
        Entity.SetAnimatorFloat("Speed", horizontalSpeed);

        // 場外へ落ちたらスタート地点へ戻す。
        if (Entity.Position.Y < -3.0f)
        {
            Entity.Position = _startPosition;
            Entity.Velocity = Vector3.Zero;
        }
    }

    private static float WrapAngle(float degrees)
    {
        while (degrees > 180.0f) degrees -= 360.0f;
        while (degrees < -180.0f) degrees += 360.0f;
        return degrees;
    }
}
