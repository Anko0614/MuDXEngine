using System.Numerics;

namespace MuDX.Scripting;

/// <summary>物理に関する問い合わせ（レイキャスト）。</summary>
public static class Physics
{
    /// <summary>
    /// レイを飛ばし、コライダ（トリガーを除く）との交点までの距離を返す。
    /// 当たらなければ -1。exclude に指定したエンティティとその子孫は除外される。
    /// </summary>
    public static float Raycast(Vector3 origin, Vector3 direction, float maxDistance,
        Entity? exclude = null)
    {
        return Native.RaycastDistance(origin.X, origin.Y, origin.Z,
            direction.X, direction.Y, direction.Z, maxDistance, exclude?.Id ?? 0);
    }

    /// <summary>レイキャストが当たったかどうかと、その距離を返す。</summary>
    public static bool TryRaycast(Vector3 origin, Vector3 direction, float maxDistance,
        out float distance, Entity? exclude = null)
    {
        distance = Raycast(origin, direction, maxDistance, exclude);
        return distance >= 0;
    }
}
