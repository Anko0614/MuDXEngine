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
    private const float JumpBufferTime = 0.12f; // 着地直前のジャンプ入力を受け付ける時間（秒）
    private const float CoyoteTime = 0.1f;      // 段差を踏み外した直後でもジャンプできる時間（秒）

    private Vector3 _startPosition;
    private float _facingYaw; // 度。モデルの正面は-Z。
    private float _jumpBufferTimer;
    private float _coyoteTimer;

    public override void OnStart()
    {
        _startPosition = Entity.Position;
        _facingYaw = 180.0f; // +Z（フィールドの奥）を向く
        _jumpBufferTimer = 0.0f;
        _coyoteTimer = 0.0f;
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

        // 接地判定: 足元から下へ短いレイを飛ばす。中心の1本だけでは段差の縁で
        // 判定が外れるため、四隅寄りにも飛ばしてどれか当たれば接地とする。
        // 上昇中は、ジャンプ直後の検出範囲内でも再ジャンプできないよう接地扱いにしない。
        bool grounded = velocity.Y <= 0.05f && IsGrounded();
        if (grounded)
        {
            _coyoteTimer = CoyoteTime;
        }
        else
        {
            _coyoteTimer = Math.Max(0.0f, _coyoteTimer - deltaTime);
        }
        if (Input.GetKeyDown(KeyCode.Space))
        {
            _jumpBufferTimer = JumpBufferTime;
        }
        else
        {
            _jumpBufferTimer = Math.Max(0.0f, _jumpBufferTimer - deltaTime);
        }
        if (_jumpBufferTimer > 0.0f && (grounded || _coyoteTimer > 0.0f))
        {
            Audio.Play("assets/jump.wav");
            velocity.Y = JumpVelocity;
            _jumpBufferTimer = 0.0f;
            _coyoteTimer = 0.0f;
        }
        Entity.Velocity = velocity;

        // アニメーションの速度パラメータへ反映する。
        Entity.SetAnimatorFloat("Speed", horizontalSpeed);

        // 場外へ落ちたらスタート地点へ戻す（向きと入力の猶予も初期化する）。
        if (Entity.Position.Y < -3.0f)
        {
            Entity.Position = _startPosition;
            Entity.Velocity = Vector3.Zero;
            _facingYaw = 180.0f;
            Entity.Rotation = new Vector3(0, _facingYaw, 0);
            _jumpBufferTimer = 0.0f;
            _coyoteTimer = 0.0f;
            Entity.SetAnimatorFloat("Speed", 0.0f);
        }
    }

    // 足元の5点（中心と四隅寄り）から下向きレイを飛ばし、どれか当たれば接地。
    private bool IsGrounded()
    {
        Vector3 position = Entity.Position;
        // Spanへのforeachはランタイムのバージョンによってプレビュー機能扱いになり
        // コンパイルエラーになる場合があるため、通常の配列とforループを使う。
        Vector3[] offsets =
        {
            new Vector3(0, 0, 0),
            new Vector3(0.09f, 0, 0.09f),
            new Vector3(-0.09f, 0, 0.09f),
            new Vector3(0.09f, 0, -0.09f),
            new Vector3(-0.09f, 0, -0.09f),
        };
        for (int i = 0; i < offsets.Length; i++)
        {
            Vector3 offset = offsets[i];
            if (Physics.TryRaycast(position + offset + new Vector3(0, 0.1f, 0),
                    new Vector3(0, -1, 0), 0.2f, out _, Entity))
            {
                return true;
            }
        }
        return false;
    }

    private static float WrapAngle(float degrees)
    {
        while (degrees > 180.0f) degrees -= 360.0f;
        while (degrees < -180.0f) degrees += 360.0f;
        return degrees;
    }
}
