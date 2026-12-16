using System;
using System.Numerics;
using MuDX.Scripting;

// 三人称カメラ: プレイヤーを追従し、マウスとQ/Eキーで回転する。
// 壁にめり込まないよう、レイキャストで距離を縮める。
public class CameraController : ScriptBehaviour
{
    // 現在のカメラの向き（度）。プレイヤーのカメラ相対移動が参照する。
    public static float YawDegrees { get; private set; }
    public static float PitchDegrees { get; private set; }

    private const float Distance = 3.2f;
    private const float MouseSensitivity = 0.25f; // 度/ピクセル
    private const float KeyRotateSpeed = 90.0f;   // 度/秒

    private Entity _player;
    private Vector3 _smoothedPosition;
    private bool _initialized;

    public override void OnStart()
    {
        YawDegrees = 0.0f;
        PitchDegrees = 18.0f;
        _player = Entity.Find("Player");
        _initialized = false;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (_player == null)
        {
            _player = Entity.Find("Player");
            if (_player == null)
            {
                return;
            }
        }

        // マウス移動で回転する（右へ動かすと右を向く、上へ動かすと上を向く）。
        YawDegrees -= Input.MouseDeltaX * MouseSensitivity;
        PitchDegrees += Input.MouseDeltaY * MouseSensitivity;
        if (Input.GetKey(KeyCode.Q)) YawDegrees += KeyRotateSpeed * deltaTime;
        if (Input.GetKey(KeyCode.E)) YawDegrees -= KeyRotateSpeed * deltaTime;
        PitchDegrees = Math.Clamp(PitchDegrees, -10.0f, 60.0f);

        float yaw = YawDegrees * MathF.PI / 180.0f;
        float pitch = PitchDegrees * MathF.PI / 180.0f;
        // エンジンの回転規約（前方 = ローカル+Z、R = Rx * Ry）での前方ベクトル。
        Vector3 forward = new Vector3(
            -MathF.Sin(yaw) * MathF.Cos(pitch),
            -MathF.Sin(pitch),
            MathF.Cos(yaw) * MathF.Cos(pitch));

        Vector3 target = _player.Position + new Vector3(0, 0.75f, 0);

        // 壁へのめり込み防止: 目標からカメラ方向へレイを飛ばす。
        float distance = Distance;
        if (Physics.TryRaycast(target, -forward, Distance, out float hit, _player))
        {
            distance = Math.Max(0.4f, hit - 0.15f);
        }
        Vector3 desired = target - forward * distance;

        if (!_initialized)
        {
            _smoothedPosition = desired;
            _initialized = true;
        }
        else
        {
            float t = 1.0f - MathF.Exp(-12.0f * deltaTime);
            _smoothedPosition += (desired - _smoothedPosition) * t;
        }
        Entity.Position = _smoothedPosition;
        Entity.Rotation = new Vector3(PitchDegrees, YawDegrees, 0);
    }
}
