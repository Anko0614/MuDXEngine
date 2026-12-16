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
    private const float MinDistance = 0.1f; // 壁際でも壁の中へ入らない最小距離
    private const float MouseSensitivity = 0.25f; // 度/ピクセル
    private const float KeyRotateSpeed = 90.0f;   // 度/秒

    private Entity _player;
    private float _smoothedDistance;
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
        // ヨーは回し続けても精度が落ちないよう [-180, 180) へ正規化する。
        YawDegrees %= 360.0f;
        if (YawDegrees >= 180.0f) YawDegrees -= 360.0f;
        if (YawDegrees < -180.0f) YawDegrees += 360.0f;

        float yaw = YawDegrees * MathF.PI / 180.0f;
        float pitch = PitchDegrees * MathF.PI / 180.0f;
        // エンジンの回転規約（前方 = ローカル+Z、R = Rx * Ry）での前方ベクトル。
        Vector3 forward = new Vector3(
            -MathF.Sin(yaw) * MathF.Cos(pitch),
            -MathF.Sin(pitch),
            MathF.Cos(yaw) * MathF.Cos(pitch));

        Vector3 target = _player.Position + new Vector3(0, 0.75f, 0);

        // 壁へのめり込み防止: 目標からカメラ方向へレイを飛ばし、距離の上限を決める。
        // 上限は壁面の手前 0.15 に置き、壁に張り付いた状態でも壁の中へ入らない。
        float limit = Distance;
        if (Physics.TryRaycast(target, -forward, Distance, out float hit, _player))
        {
            limit = Math.Clamp(hit - 0.15f, MinDistance, Distance);
        }

        // 距離だけを滑らかにする。位置そのものを補間すると、高速回転時に
        // カメラがプレイヤーや壁を横切ってしまうため、位置は毎ステップ
        // 「目標 - 前方 × 距離」で決め、距離の伸びだけを鈍らせる。
        // 壁へ近づく方向は上限で即座に切り、離れる方向は滑らかに戻る。
        // 目標が瞬間移動した場合（落下復帰など）も位置は即座に追従する。
        if (!_initialized)
        {
            _smoothedDistance = limit;
            _initialized = true;
        }
        else
        {
            float t = 1.0f - MathF.Exp(-12.0f * deltaTime);
            _smoothedDistance += (Distance - _smoothedDistance) * t;
        }
        float distance = Math.Min(_smoothedDistance, limit);

        Entity.Position = target - forward * distance;
        Entity.Rotation = new Vector3(PitchDegrees, YawDegrees, 0);
    }
}
