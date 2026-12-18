using System.Numerics;

namespace MuDX.Scripting;

/// <summary>ルートモーション（腰ボーンの平行移動）の扱い。</summary>
public enum RootMotionMode
{
    /// <summary>従来動作: ルート移動をボーンにそのまま適用する。</summary>
    BoneRoot = 0,

    /// <summary>その場再生: 水平移動をクリップ開始位置に固定する（上下動は残る）。</summary>
    InPlace = 1,

    /// <summary>ルートモーション: 水平移動をエンティティへ適用し、ボーンはその場に固定する。</summary>
    ApplyToEntity = 2,
}

/// <summary>画面固定UIボタンの見た目状態。</summary>
public enum UiButtonState
{
    /// <summary>通常。</summary>
    Normal = 0,

    /// <summary>ポインタが乗っている。</summary>
    Hover = 1,

    /// <summary>押されている。</summary>
    Pressed = 2,
}

/// <summary>
/// シーン内のエンティティへの参照。
/// 位置・回転・速度などはネイティブ側の実体を直接読み書きする。
/// 削除済みのエンティティに対する操作は安全に無視される。
/// </summary>
public sealed class Entity : IEquatable<Entity>
{
    internal uint Id { get; }

    internal Entity(uint id)
    {
        Id = id;
    }

    internal static Entity FromId(uint id) => new Entity(id);

    /// <summary>エンティティ名。</summary>
    public string Name => Native.GetEntityName(Id) ?? string.Empty;

    /// <summary>エンティティがまだ存在するか。</summary>
    public bool IsValid => Native.GetEntityName(Id) != null;

    /// <summary>ワールド座標での位置。</summary>
    public Vector3 Position
    {
        get => ToVector3(Native.GetPosition(Id));
        set => Native.SetPosition(Id, FromVector3(value));
    }

    /// <summary>回転（度、XYZ各軸）。</summary>
    public Vector3 Rotation
    {
        get => ToVector3(Native.GetRotation(Id));
        set => Native.SetRotation(Id, FromVector3(value));
    }

    /// <summary>拡大率。</summary>
    public Vector3 Scale
    {
        get => ToVector3(Native.GetScale(Id));
        set => Native.SetScale(Id, FromVector3(value));
    }

    /// <summary>Rigidbodyの速度（Rigidbodyがない場合はゼロ）。</summary>
    public Vector3 Velocity
    {
        get => ToVector3(Native.GetVelocity(Id));
        set => Native.SetVelocity(Id, FromVector3(value));
    }

    /// <summary>ワールド座標で移動する。</summary>
    public void Move(Vector3 delta) => Position += delta;

    /// <summary>ワールド座標で移動する。</summary>
    public void Move(float x, float y, float z) => Move(new Vector3(x, y, z));

    /// <summary>回転を加える（度）。</summary>
    public void Rotate(Vector3 degrees) => Rotation += degrees;

    /// <summary>回転を加える（度）。</summary>
    public void Rotate(float x, float y, float z) => Rotate(new Vector3(x, y, z));

    /// <summary>メッシュ/スプライト/画面固定UIの色を設定する（各成分0〜1、aは透明度）。</summary>
    public void SetColor(float r, float g, float b, float a) => Native.SetColor(Id, r, g, b, a);

    /// <summary>パーティクルを一度に放出する（ParticleEmitterが必要）。</summary>
    public void EmitParticles(int count) => Native.EmitParticles(Id, count);

    /// <summary>継続放出の開始・停止。</summary>
    public void SetParticleEmission(bool enabled) => Native.SetParticleEmission(Id, enabled);

    /// <summary>ブレンドシェイプのウェイトを設定する（0〜1が目安。Animatorが無ければ追加される）。</summary>
    public void SetBlendShape(string name, float weight) => Native.SetBlendShape(Id, name, weight);

    /// <summary>ブレンドシェイプのウェイトを取得する（未設定は0。eye_closeは瞬きの値も反映する）。</summary>
    public float GetBlendShape(string name) => Native.GetBlendShape(Id, name);

    /// <summary>モーションクリップを再生する（名前が空ならAnimatorのクリップ）。</summary>
    public void PlayAnimation(string clipName = "") => Native.PlayAnimation(Id, clipName);

    /// <summary>モーションクリップの再生を止める。</summary>
    public void StopAnimation() => Native.StopAnimation(Id);

    /// <summary>モーションクリップを再生中かどうか。</summary>
    public bool IsAnimationPlaying => Native.IsAnimationPlaying(Id);

    /// <summary>ステートマシンのFloatパラメータを設定する（Animatorが無ければ追加される）。</summary>
    public void SetAnimatorFloat(string name, float value) => Native.SetAnimatorFloat(Id, name, value);

    /// <summary>ステートマシンのBoolパラメータを設定する（Animatorが無ければ追加される）。</summary>
    public void SetAnimatorBool(string name, bool value) => Native.SetAnimatorBool(Id, name, value);

    /// <summary>ステートマシンのトリガーを立てる（遷移成立時に消費される）。</summary>
    public void SetAnimatorTrigger(string name) => Native.SetAnimatorTrigger(Id, name);

    /// <summary>ステートマシンのFloatパラメータを取得する（未設定は既定値または0）。</summary>
    public float GetAnimatorFloat(string name) => Native.GetAnimatorFloat(Id, name);

    /// <summary>ステートマシンのBoolパラメータを取得する（未設定は既定値またはfalse）。</summary>
    public bool GetAnimatorBool(string name) => Native.GetAnimatorBool(Id, name);

    /// <summary>ステートマシンの現在のステート名（未使用時は空文字列）。</summary>
    public string CurrentAnimationState => Native.GetCurrentAnimationState(Id);

    /// <summary>指定ステートへ即時遷移する（クロスフェード付き）。</summary>
    public void PlayAnimationState(string stateName) => Native.PlayAnimationState(Id, stateName);

    /// <summary>スプリングボーン（髪・スカート等の揺れ物理）の有効/無効。</summary>
    public bool SpringEnabled
    {
        get => Native.GetSpringEnabled(Id);
        set => Native.SetSpringEnabled(Id, value);
    }

    /// <summary>視線IKの対象エンティティを設定する（Animatorが無ければ追加される）。</summary>
    public void SetLookAtTarget(string entityName) => Native.SetLookAtTarget(Id, entityName);

    /// <summary>視線IKを解除する。</summary>
    public void ClearLookAtTarget() => Native.ClearLookAtTarget(Id);

    /// <summary>視線IKの効き具合（0〜1）。</summary>
    public float LookAtWeight
    {
        get => Native.GetLookAtWeight(Id);
        set => Native.SetLookAtWeight(Id, value);
    }

    /// <summary>視線追従の応答時間（秒、0で即時追従）。</summary>
    public float LookAtSmoothTime
    {
        get => Native.GetLookAtSmoothTime(Id);
        set => Native.SetLookAtSmoothTime(Id, value);
    }

    /// <summary>足IK（地面への接地）の有効/無効。</summary>
    public bool FootIkEnabled
    {
        get => Native.GetFootIkEnabled(Id);
        set => Native.SetFootIkEnabled(Id, value);
    }

    /// <summary>汎用IKチェーンのウェイトを設定する（根ボーン名で指定、0〜1）。</summary>
    public void SetIkChainWeight(string rootBoneName, float weight) =>
        Native.SetIkChainWeight(Id, rootBoneName, weight);

    /// <summary>汎用IKチェーンのウェイトを取得する（未定義は0）。</summary>
    public float GetIkChainWeight(string rootBoneName) => Native.GetIkChainWeight(Id, rootBoneName);

    /// <summary>
    /// ルートモーションの扱い（Animatorが無ければ追加される）。
    /// InPlaceでその場再生、ApplyToEntityでモーションの移動をエンティティへ適用する。
    /// </summary>
    public RootMotionMode RootMotionMode
    {
        get => (RootMotionMode)Native.GetRootMotionMode(Id);
        set => Native.SetRootMotionMode(Id, (int)value);
    }

    /// <summary>テキスト表示の文字列（TextRenderer）。コンポーネントが無ければ追加される。</summary>
    public string Text
    {
        get => Native.GetText(Id);
        set => Native.SetText(Id, value);
    }

    /// <summary>画面固定UIの文字列（UI Text / ボタンラベル）。UI要素が無ければテキスト要素として追加される。</summary>
    public string UiText
    {
        get => Native.GetUiText(Id);
        set => Native.SetUiText(Id, value);
    }

    /// <summary>画面固定UI要素の表示・非表示（UI要素が無い場合は false）。</summary>
    public bool UiVisible
    {
        get => Native.GetUiVisible(Id);
        set => Native.SetUiVisible(Id, value);
    }

    /// <summary>画面固定UIボタンの見た目状態（ボタンでない場合は Normal）。</summary>
    public UiButtonState UiButtonState => (UiButtonState)Native.GetUiButtonState(Id);

    /// <summary>Rigidbodyの速度に加算する。</summary>
    public void AddVelocity(Vector3 delta) => Velocity += delta;

    /// <summary>エンティティを削除する（子エンティティも一緒に消える）。</summary>
    public void Destroy() => Native.DestroyEntity(Id);

    /// <summary>名前でエンティティを探す。見つからない場合は null。</summary>
    public static Entity? Find(string name)
    {
        uint id = Native.FindEntity(name);
        return id == 0 ? null : new Entity(id);
    }

    /// <summary>新しいエンティティを作る。</summary>
    public static Entity Create(string name)
    {
        return new Entity(Native.CreateEntity(name));
    }

    public bool Equals(Entity? other) => other != null && Id == other.Id;

    public override bool Equals(object? obj) => Equals(obj as Entity);

    public override int GetHashCode() => Id.GetHashCode();

    public override string ToString() => Name;

    private static Vector3 ToVector3(NativeVec3 value) => new Vector3(value.X, value.Y, value.Z);

    private static NativeVec3 FromVector3(Vector3 value) =>
        new NativeVec3 { X = value.X, Y = value.Y, Z = value.Z };
}
