#include "ScriptSystem.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../Core/Log.h"
#include "../Core/Math.h"
#include "AnimationSystem.h"
#include "AudioSystem.h"
#include "ParticleSystem.h"
#include "ScreenUi.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#define MUDX_CDECL __cdecl
#else
#include <dlfcn.h>
#include <unistd.h>
#define MUDX_CDECL
#endif

namespace MuDX::Engine {

namespace {

constexpr float kDegToRad = 3.14159265f / 180.0f;
constexpr float kRadToDeg = 180.0f / 3.14159265f;

// ---- マネージド側（MuDX.Scripting）との共有定義 ----
// レイアウトは MuDX.Scripting/NativeApi.cs と一致させること。

struct NativeVec3 {
    float x;
    float y;
    float z;
};

struct NativeApiTable {
    void (MUDX_CDECL* Log)(const char*);
    void (MUDX_CDECL* LogError)(const char*);
    int (MUDX_CDECL* GetEntityName)(std::uint32_t, char*, int);
    std::uint32_t (MUDX_CDECL* FindEntity)(const char*);
    std::uint32_t (MUDX_CDECL* CreateEntity)(const char*);
    void (MUDX_CDECL* DestroyEntity)(std::uint32_t);
    NativeVec3 (MUDX_CDECL* GetPosition)(std::uint32_t);
    void (MUDX_CDECL* SetPosition)(std::uint32_t, NativeVec3);
    NativeVec3 (MUDX_CDECL* GetRotation)(std::uint32_t);
    void (MUDX_CDECL* SetRotation)(std::uint32_t, NativeVec3);
    NativeVec3 (MUDX_CDECL* GetScale)(std::uint32_t);
    void (MUDX_CDECL* SetScale)(std::uint32_t, NativeVec3);
    void (MUDX_CDECL* SetColor)(std::uint32_t, float, float, float, float);
    NativeVec3 (MUDX_CDECL* GetVelocity)(std::uint32_t);
    void (MUDX_CDECL* SetVelocity)(std::uint32_t, NativeVec3);
    int (MUDX_CDECL* IsKeyDown)(int);
    int (MUDX_CDECL* IsKeyPressed)(int);
    int (MUDX_CDECL* IsMouseDown)(int);
    void (MUDX_CDECL* LoadScene)(const char*);
    void (MUDX_CDECL* SetText)(std::uint32_t, const char*);
    const char* (MUDX_CDECL* GetText)(std::uint32_t);
    void (MUDX_CDECL* PlaySound)(const char*, float, int, float);
    void (MUDX_CDECL* StopAllSounds)();
    void (MUDX_CDECL* SetMasterVolume)(float);
    void (MUDX_CDECL* EmitParticles)(std::uint32_t, int);
    void (MUDX_CDECL* SetParticleEmission)(std::uint32_t, int);
    void (MUDX_CDECL* SetBlendShape)(std::uint32_t, const char*, float);
    float (MUDX_CDECL* GetBlendShape)(std::uint32_t, const char*);
    void (MUDX_CDECL* PlayAnimation)(std::uint32_t, const char*);
    void (MUDX_CDECL* StopAnimation)(std::uint32_t);
    int (MUDX_CDECL* IsAnimationPlaying)(std::uint32_t);
    void (MUDX_CDECL* SetAnimatorFloat)(std::uint32_t, const char*, float);
    void (MUDX_CDECL* SetAnimatorBool)(std::uint32_t, const char*, int);
    void (MUDX_CDECL* SetAnimatorTrigger)(std::uint32_t, const char*);
    float (MUDX_CDECL* GetAnimatorFloat)(std::uint32_t, const char*);
    int (MUDX_CDECL* GetAnimatorBool)(std::uint32_t, const char*);
    int (MUDX_CDECL* GetCurrentAnimationState)(std::uint32_t, char*, int);
    void (MUDX_CDECL* PlayAnimationState)(std::uint32_t, const char*);
    void (MUDX_CDECL* SetSpringEnabled)(std::uint32_t, int);
    int (MUDX_CDECL* GetSpringEnabled)(std::uint32_t);
    void (MUDX_CDECL* SetLookAtTarget)(std::uint32_t, const char*);
    void (MUDX_CDECL* ClearLookAtTarget)(std::uint32_t);
    void (MUDX_CDECL* SetLookAtWeight)(std::uint32_t, float);
    float (MUDX_CDECL* GetLookAtWeight)(std::uint32_t);
    void (MUDX_CDECL* SetFootIkEnabled)(std::uint32_t, int);
    int (MUDX_CDECL* GetFootIkEnabled)(std::uint32_t);
    void (MUDX_CDECL* SetIkChainWeight)(std::uint32_t, const char*, float);
    float (MUDX_CDECL* GetIkChainWeight)(std::uint32_t, const char*);
    void (MUDX_CDECL* SetRootMotionMode)(std::uint32_t, int);
    int (MUDX_CDECL* GetRootMotionMode)(std::uint32_t);
    void (MUDX_CDECL* SetLookAtSmoothTime)(std::uint32_t, float);
    float (MUDX_CDECL* GetLookAtSmoothTime)(std::uint32_t);
    float (MUDX_CDECL* GetMouseDeltaX)();
    float (MUDX_CDECL* GetMouseDeltaY)();
    float (MUDX_CDECL* RaycastDistance)(float, float, float, float, float, float, float,
                                        std::uint32_t);
    // 発生源付きログ（level: 0=Info, 1=Warning, 2=Error）。診断・例外のエラージャンプ用。
    void (MUDX_CDECL* LogWithSource)(const char*, const char*, int, int, int);
    // 画面固定UI（末尾追加。C#側 NativeApi.cs と順序一致させること）。
    void (MUDX_CDECL* SetUiText)(std::uint32_t, const char*);
    const char* (MUDX_CDECL* GetUiText)(std::uint32_t);
    void (MUDX_CDECL* SetUiVisible)(std::uint32_t, int);
    int (MUDX_CDECL* GetUiVisible)(std::uint32_t);
    // ボタンの見た目状態（0=通常、1=ホバー、2=押下）。
    int (MUDX_CDECL* GetUiButtonState)(std::uint32_t);
};

// ネイティブAPIが参照する実行中コンテキスト（単一スレッドのゲームループ前提）。
struct ScriptContext {
    Scene* scene = nullptr;
    AudioSystem* audio = nullptr;
    ParticleSystem* particles = nullptr;
    AnimationSystem* animation = nullptr;
    ScreenUiSystem* screenUi = nullptr;
    const Platform::Input* input = nullptr;
    std::vector<std::uint32_t>* pendingDestroy = nullptr;
    std::string* pendingSceneLoad = nullptr;
    bool* hasPendingSceneLoad = nullptr;
};

ScriptContext g_context;

Entity* ResolveEntity(std::uint32_t id) {
    return g_context.scene ? g_context.scene->FindEntity(id) : nullptr;
}

void MUDX_CDECL NativeLog(const char* message) {
    Core::LogInfo(message ? message : "");
}

void MUDX_CDECL NativeLogError(const char* message) {
    Core::LogError(message ? message : "");
}

void MUDX_CDECL NativeLogWithSource(const char* message, const char* sourcePath, int line,
                                    int column, int level) {
    Core::LogLevel logLevel = Core::LogLevel::Info;
    if (level == 1) {
        logLevel = Core::LogLevel::Warning;
    } else if (level >= 2) {
        logLevel = Core::LogLevel::Error;
    }
    Core::LogWithSource(logLevel, message ? message : "", sourcePath ? sourcePath : "", line,
                        column);
}

int MUDX_CDECL NativeGetEntityName(std::uint32_t id, char* buffer, int capacity) {
    const Entity* entity = ResolveEntity(id);
    if (!entity || !buffer || capacity <= 0) {
        return -1;
    }
    const std::size_t length =
        std::min(entity->name.size(), static_cast<std::size_t>(capacity - 1));
    std::memcpy(buffer, entity->name.data(), length);
    buffer[length] = '\0';
    return static_cast<int>(length);
}

std::uint32_t MUDX_CDECL NativeFindEntity(const char* name) {
    if (!g_context.scene || !name) {
        return 0;
    }
    for (const Entity& entity : g_context.scene->GetEntities()) {
        if (entity.name == name) {
            return entity.id;
        }
    }
    return 0;
}

std::uint32_t MUDX_CDECL NativeCreateEntity(const char* name) {
    if (!g_context.scene) {
        return 0;
    }
    return g_context.scene->CreateEntity(name ? name : "Entity").id;
}

void MUDX_CDECL NativeDestroyEntity(std::uint32_t id) {
    if (g_context.pendingDestroy) {
        g_context.pendingDestroy->push_back(id);
    }
}

NativeVec3 MUDX_CDECL NativeGetPosition(std::uint32_t id) {
    const Entity* entity = ResolveEntity(id);
    if (!entity) {
        return {};
    }
    const Core::Vec3 position = g_context.scene->GetWorldPosition(*entity);
    return {position.x, position.y, position.z};
}

void MUDX_CDECL NativeSetPosition(std::uint32_t id, NativeVec3 value) {
    if (Entity* entity = ResolveEntity(id)) {
        g_context.scene->SetWorldPosition(*entity, {value.x, value.y, value.z});
    }
}

NativeVec3 MUDX_CDECL NativeGetRotation(std::uint32_t id) {
    const Entity* entity = ResolveEntity(id);
    if (!entity) {
        return {};
    }
    const Core::Vec3 rotation = entity->transform.rotation * kRadToDeg;
    return {rotation.x, rotation.y, rotation.z};
}

void MUDX_CDECL NativeSetRotation(std::uint32_t id, NativeVec3 value) {
    // 非有限値はTransformへ入れない（NaN伝播でシーンが壊れるため）。
    if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) {
        return;
    }
    if (Entity* entity = ResolveEntity(id)) {
        entity->transform.rotation = {value.x * kDegToRad, value.y * kDegToRad,
                                      value.z * kDegToRad};
    }
}

NativeVec3 MUDX_CDECL NativeGetScale(std::uint32_t id) {
    const Entity* entity = ResolveEntity(id);
    if (!entity) {
        return {1.0f, 1.0f, 1.0f};
    }
    const Core::Vec3 scale = entity->transform.scale;
    return {scale.x, scale.y, scale.z};
}

void MUDX_CDECL NativeSetScale(std::uint32_t id, NativeVec3 value) {
    if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) {
        return;
    }
    if (Entity* entity = ResolveEntity(id)) {
        entity->transform.scale = {value.x, value.y, value.z};
    }
}

void MUDX_CDECL NativeSetColor(std::uint32_t id, float r, float g, float b, float a) {
    if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b) || !std::isfinite(a)) {
        return;
    }
    if (Entity* entity = ResolveEntity(id)) {
        if (entity->meshRenderer) {
            entity->meshRenderer->color = {r, g, b, a};
        }
        if (entity->spriteRenderer) {
            entity->spriteRenderer->color = {r, g, b, a};
        }
        if (entity->uiElement) {
            entity->uiElement->color = {r, g, b, a};
        }
    }
}

NativeVec3 MUDX_CDECL NativeGetVelocity(std::uint32_t id) {
    const Entity* entity = ResolveEntity(id);
    if (!entity || !entity->rigidbody) {
        return {};
    }
    const Core::Vec3 velocity = entity->rigidbody->velocity;
    return {velocity.x, velocity.y, velocity.z};
}

void MUDX_CDECL NativeSetVelocity(std::uint32_t id, NativeVec3 value) {
    if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) {
        return;
    }
    if (Entity* entity = ResolveEntity(id); entity && entity->rigidbody) {
        entity->rigidbody->velocity = {value.x, value.y, value.z};
    }
}

// KeyCode（MuDX.Scripting/Input.cs）の数値から入力を引く。
bool QueryKey(int code, bool pressed) {
    if (!g_context.input) {
        return false;
    }
    using Platform::Key;
    const auto check = [pressed](Key key) {
        // スクリプト向けはゲーム入力ゲートを通す（エディタではGameパネルへ
        // ホバー/フォーカスがある間だけ届く。Playerでは常に有効）。
        return pressed ? g_context.input->IsKeyPressedStep(key)
                       : g_context.input->IsKeyDownForGame(key);
    };
    switch (code) {
    case 0: return check(Key::Left);
    case 1: return check(Key::Right);
    case 2: return check(Key::Up);
    case 3: return check(Key::Down);
    case 4: return check(Key::W);
    case 5: return check(Key::A);
    case 6: return check(Key::S);
    case 7: return check(Key::D);
    case 8: return check(Key::Q);
    case 9: return check(Key::E);
    case 10: return check(Key::R);
    case 11: return check(Key::Space);
    case 12: return check(Key::Escape);
    case 13: return check(Key::Enter);
    case 14: return check(Key::Delete);
    case 15: return check(Key::Num1);
    case 16: return check(Key::Num2);
    case 17: return check(Key::Num3);
    case 18: return check(Key::F1);
    case 19: return check(Key::M);
    case 20: return check(Key::LeftShift) || check(Key::RightShift);
    case 21: return check(Key::LeftControl) || check(Key::RightControl);
    case 22: return check(Key::LeftAlt) || check(Key::RightAlt);
    default: return false;
    }
}

int MUDX_CDECL NativeIsKeyDown(int code) {
    return QueryKey(code, false) ? 1 : 0;
}

int MUDX_CDECL NativeIsKeyPressed(int code) {
    return QueryKey(code, true) ? 1 : 0;
}

void MUDX_CDECL NativeSetText(std::uint32_t id, const char* text) {
    Entity* entity = ResolveEntity(id);
    if (!entity) {
        return;
    }
    if (!entity->textRenderer) {
        entity->textRenderer = TextRendererComponent{};
    }
    entity->textRenderer->text = text ? text : "";
}

const char* MUDX_CDECL NativeGetText(std::uint32_t id) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !entity->textRenderer) {
        return "";
    }
    // 呼び出し側が即座にコピーする前提で、スレッドローカルなバッファを返す。
    thread_local std::string buffer;
    buffer = entity->textRenderer->text;
    return buffer.c_str();
}

void MUDX_CDECL NativeSetUiText(std::uint32_t id, const char* text) {
    Entity* entity = ResolveEntity(id);
    if (!entity) {
        return;
    }
    if (!entity->uiElement) {
        // TextRenderer の SetText と同じく、無ければテキスト要素として追加する。
        entity->uiElement = MakeDefaultUiText();
    }
    entity->uiElement->text = text ? text : "";
}

const char* MUDX_CDECL NativeGetUiText(std::uint32_t id) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !entity->uiElement) {
        return "";
    }
    thread_local std::string buffer;
    buffer = entity->uiElement->text;
    return buffer.c_str();
}

void MUDX_CDECL NativeSetUiVisible(std::uint32_t id, int visible) {
    if (Entity* entity = ResolveEntity(id); entity && entity->uiElement) {
        entity->uiElement->visible = visible != 0;
    }
}

int MUDX_CDECL NativeGetUiVisible(std::uint32_t id) {
    const Entity* entity = ResolveEntity(id);
    return entity && entity->uiElement && entity->uiElement->visible ? 1 : 0;
}

int MUDX_CDECL NativeGetUiButtonState(std::uint32_t id) {
    if (!g_context.screenUi) {
        return 0;
    }
    return static_cast<int>(g_context.screenUi->GetButtonVisualState(id));
}

void MUDX_CDECL NativePlaySound(const char* path, float volume, int loop, float pitch) {
    if (g_context.audio && path) {
        g_context.audio->Play(path, volume, loop != 0, pitch);
    }
}

void MUDX_CDECL NativeStopAllSounds() {
    if (g_context.audio) {
        g_context.audio->StopAll();
    }
}

void MUDX_CDECL NativeSetMasterVolume(float volume) {
    if (g_context.audio) {
        g_context.audio->SetMasterVolume(volume);
    }
}

void MUDX_CDECL NativeEmitParticles(std::uint32_t id, int count) {
    if (g_context.particles && g_context.scene) {
        g_context.particles->Emit(*g_context.scene, id, count);
    }
}

void MUDX_CDECL NativeSetParticleEmission(std::uint32_t id, int enabled) {
    if (g_context.particles) {
        g_context.particles->SetEmission(id, enabled != 0);
    }
}

void MUDX_CDECL NativeSetBlendShape(std::uint32_t id, const char* name, float weight) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !name || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->SetBlendShape(id, name, weight);
}

float MUDX_CDECL NativeGetBlendShape(std::uint32_t id, const char* name) {
    if (!name || !g_context.animation || !ResolveEntity(id)) {
        return 0.0f;
    }
    return g_context.animation->GetBlendShape(id, name);
}

void MUDX_CDECL NativePlayAnimation(std::uint32_t id, const char* clipName) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->PlayAnimation(id, clipName ? clipName : "");
}

void MUDX_CDECL NativeStopAnimation(std::uint32_t id) {
    if (g_context.animation && ResolveEntity(id)) {
        g_context.animation->StopAnimation(id);
    }
}

int MUDX_CDECL NativeIsAnimationPlaying(std::uint32_t id) {
    if (!g_context.animation || !ResolveEntity(id)) {
        return 0;
    }
    return g_context.animation->IsAnimationPlaying(id) ? 1 : 0;
}

void MUDX_CDECL NativeSetAnimatorFloat(std::uint32_t id, const char* name, float value) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !name || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->SetAnimatorFloat(id, name, value);
}

void MUDX_CDECL NativeSetAnimatorBool(std::uint32_t id, const char* name, int value) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !name || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->SetAnimatorBool(id, name, value != 0);
}

void MUDX_CDECL NativeSetAnimatorTrigger(std::uint32_t id, const char* name) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !name || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->SetAnimatorTrigger(id, name);
}

float MUDX_CDECL NativeGetAnimatorFloat(std::uint32_t id, const char* name) {
    if (!name || !g_context.animation || !ResolveEntity(id)) {
        return 0.0f;
    }
    return g_context.animation->GetAnimatorFloat(id, name);
}

int MUDX_CDECL NativeGetAnimatorBool(std::uint32_t id, const char* name) {
    if (!name || !g_context.animation || !ResolveEntity(id)) {
        return 0;
    }
    return g_context.animation->GetAnimatorBool(id, name) ? 1 : 0;
}

int MUDX_CDECL NativeGetCurrentAnimationState(std::uint32_t id, char* buffer, int capacity) {
    if (!g_context.animation || !buffer || capacity <= 0 || !ResolveEntity(id)) {
        return -1;
    }
    const std::string stateName = g_context.animation->GetCurrentStateName(id);
    const std::size_t length =
        std::min(stateName.size(), static_cast<std::size_t>(capacity - 1));
    std::memcpy(buffer, stateName.data(), length);
    buffer[length] = '\0';
    return static_cast<int>(length);
}

void MUDX_CDECL NativePlayAnimationState(std::uint32_t id, const char* stateName) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !stateName || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->PlayAnimationState(id, stateName);
}

void MUDX_CDECL NativeSetSpringEnabled(std::uint32_t id, int enabled) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->SetSpringEnabled(id, enabled != 0);
}

int MUDX_CDECL NativeGetSpringEnabled(std::uint32_t id) {
    if (!ResolveEntity(id) || !g_context.animation) {
        return 0;
    }
    return g_context.animation->IsSpringEnabled(id) ? 1 : 0;
}

void MUDX_CDECL NativeSetLookAtTarget(std::uint32_t id, const char* entityName) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !entityName || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->SetLookAtTarget(id, entityName);
}

void MUDX_CDECL NativeClearLookAtTarget(std::uint32_t id) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->ClearLookAtTarget(id);
}

void MUDX_CDECL NativeSetLookAtWeight(std::uint32_t id, float weight) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->SetLookAtWeight(id, weight);
}

float MUDX_CDECL NativeGetLookAtWeight(std::uint32_t id) {
    if (!ResolveEntity(id) || !g_context.animation) {
        return 1.0f;
    }
    return g_context.animation->GetLookAtWeight(id);
}

void MUDX_CDECL NativeSetFootIkEnabled(std::uint32_t id, int enabled) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->SetFootIkEnabled(id, enabled != 0);
}

int MUDX_CDECL NativeGetFootIkEnabled(std::uint32_t id) {
    if (!ResolveEntity(id) || !g_context.animation) {
        return 0;
    }
    return g_context.animation->IsFootIkEnabled(id) ? 1 : 0;
}

void MUDX_CDECL NativeSetIkChainWeight(std::uint32_t id, const char* rootBoneName,
                                       float weight) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !rootBoneName || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->SetIkChainWeight(id, rootBoneName, weight);
}

float MUDX_CDECL NativeGetIkChainWeight(std::uint32_t id, const char* rootBoneName) {
    if (!ResolveEntity(id) || !rootBoneName || !g_context.animation) {
        return 0.0f;
    }
    return g_context.animation->GetIkChainWeight(id, rootBoneName);
}

void MUDX_CDECL NativeSetRootMotionMode(std::uint32_t id, int mode) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !g_context.animation || mode < 0 || mode > 2) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->SetRootMotionMode(id, static_cast<RootMotionMode>(mode));
}

int MUDX_CDECL NativeGetRootMotionMode(std::uint32_t id) {
    if (!ResolveEntity(id) || !g_context.animation) {
        return 0;
    }
    return static_cast<int>(g_context.animation->GetRootMotionMode(id));
}

void MUDX_CDECL NativeSetLookAtSmoothTime(std::uint32_t id, float smoothTime) {
    Entity* entity = ResolveEntity(id);
    if (!entity || !g_context.animation) {
        return;
    }
    if (!entity->animator) {
        entity->animator = AnimatorComponent{};
    }
    g_context.animation->SetLookAtSmoothTime(id, smoothTime);
}

float MUDX_CDECL NativeGetLookAtSmoothTime(std::uint32_t id) {
    if (!ResolveEntity(id) || !g_context.animation) {
        return 0.15f;
    }
    return g_context.animation->GetLookAtSmoothTime(id);
}

void MUDX_CDECL NativeLoadScene(const char* path) {
    if (g_context.pendingSceneLoad && g_context.hasPendingSceneLoad) {
        *g_context.pendingSceneLoad = path ? path : "";
        *g_context.hasPendingSceneLoad = true;
    }
}

int MUDX_CDECL NativeIsMouseDown(int code) {
    if (!g_context.input) {
        return 0;
    }
    switch (code) {
    case 0: return g_context.input->IsMouseButtonDownForGame(Platform::MouseButton::Left) ? 1 : 0;
    case 1: return g_context.input->IsMouseButtonDownForGame(Platform::MouseButton::Right) ? 1 : 0;
    case 2: return g_context.input->IsMouseButtonDownForGame(Platform::MouseButton::Middle) ? 1 : 0;
    default: return 0;
    }
}

float MUDX_CDECL NativeGetMouseDeltaX() {
    return g_context.input ? g_context.input->GetMouseDeltaStep().x : 0.0f;
}

float MUDX_CDECL NativeGetMouseDeltaY() {
    return g_context.input ? g_context.input->GetMouseDeltaStep().y : 0.0f;
}

// レイキャストし、交点までの距離を返す。当たらなければ -1。
float MUDX_CDECL NativeRaycastDistance(float originX, float originY, float originZ,
                                       float directionX, float directionY, float directionZ,
                                       float maxDistance, std::uint32_t excludeEntityId) {
    if (!g_context.scene) {
        return -1.0f;
    }
    RaycastHit hit;
    if (!g_context.scene->Raycast({originX, originY, originZ},
                                  {directionX, directionY, directionZ}, maxDistance,
                                  excludeEntityId, hit)) {
        return -1.0f;
    }
    return hit.distance;
}

NativeApiTable MakeNativeApiTable() {
    NativeApiTable table{};
    table.Log = &NativeLog;
    table.LogError = &NativeLogError;
    table.GetEntityName = &NativeGetEntityName;
    table.FindEntity = &NativeFindEntity;
    table.CreateEntity = &NativeCreateEntity;
    table.DestroyEntity = &NativeDestroyEntity;
    table.GetPosition = &NativeGetPosition;
    table.SetPosition = &NativeSetPosition;
    table.GetRotation = &NativeGetRotation;
    table.SetRotation = &NativeSetRotation;
    table.GetScale = &NativeGetScale;
    table.SetScale = &NativeSetScale;
    table.SetColor = &NativeSetColor;
    table.GetVelocity = &NativeGetVelocity;
    table.SetVelocity = &NativeSetVelocity;
    table.IsKeyDown = &NativeIsKeyDown;
    table.IsKeyPressed = &NativeIsKeyPressed;
    table.IsMouseDown = &NativeIsMouseDown;
    table.LoadScene = &NativeLoadScene;
    table.SetText = &NativeSetText;
    table.GetText = &NativeGetText;
    table.PlaySound = &NativePlaySound;
    table.StopAllSounds = &NativeStopAllSounds;
    table.SetMasterVolume = &NativeSetMasterVolume;
    table.EmitParticles = &NativeEmitParticles;
    table.SetParticleEmission = &NativeSetParticleEmission;
    table.SetBlendShape = &NativeSetBlendShape;
    table.GetBlendShape = &NativeGetBlendShape;
    table.PlayAnimation = &NativePlayAnimation;
    table.StopAnimation = &NativeStopAnimation;
    table.IsAnimationPlaying = &NativeIsAnimationPlaying;
    table.SetAnimatorFloat = &NativeSetAnimatorFloat;
    table.SetAnimatorBool = &NativeSetAnimatorBool;
    table.SetAnimatorTrigger = &NativeSetAnimatorTrigger;
    table.GetAnimatorFloat = &NativeGetAnimatorFloat;
    table.GetAnimatorBool = &NativeGetAnimatorBool;
    table.GetCurrentAnimationState = &NativeGetCurrentAnimationState;
    table.PlayAnimationState = &NativePlayAnimationState;
    table.SetSpringEnabled = &NativeSetSpringEnabled;
    table.GetSpringEnabled = &NativeGetSpringEnabled;
    table.SetLookAtTarget = &NativeSetLookAtTarget;
    table.ClearLookAtTarget = &NativeClearLookAtTarget;
    table.SetLookAtWeight = &NativeSetLookAtWeight;
    table.GetLookAtWeight = &NativeGetLookAtWeight;
    table.SetFootIkEnabled = &NativeSetFootIkEnabled;
    table.GetFootIkEnabled = &NativeGetFootIkEnabled;
    table.SetIkChainWeight = &NativeSetIkChainWeight;
    table.GetIkChainWeight = &NativeGetIkChainWeight;
    table.SetRootMotionMode = &NativeSetRootMotionMode;
    table.GetRootMotionMode = &NativeGetRootMotionMode;
    table.SetLookAtSmoothTime = &NativeSetLookAtSmoothTime;
    table.GetLookAtSmoothTime = &NativeGetLookAtSmoothTime;
    table.GetMouseDeltaX = &NativeGetMouseDeltaX;
    table.GetMouseDeltaY = &NativeGetMouseDeltaY;
    table.RaycastDistance = &NativeRaycastDistance;
    table.LogWithSource = &NativeLogWithSource;
    table.SetUiText = &NativeSetUiText;
    table.GetUiText = &NativeGetUiText;
    table.SetUiVisible = &NativeSetUiVisible;
    table.GetUiVisible = &NativeGetUiVisible;
    table.GetUiButtonState = &NativeGetUiButtonState;
    return table;
}

// ---- hostfxr（.NETランタイムのホスティング） ----

#if defined(_WIN32)
using char_t = wchar_t;
#else
using char_t = char;
#endif

using hostfxr_handle = void*;
struct hostfxr_initialize_parameters {
    std::size_t size;
    const char_t* host_path;
    const char_t* dotnet_root;
};
using hostfxr_initialize_for_runtime_config_fn = std::int32_t (*)(
    const char_t*, const hostfxr_initialize_parameters*, hostfxr_handle*);
using hostfxr_get_runtime_delegate_fn = std::int32_t (*)(hostfxr_handle, std::int32_t, void**);
using hostfxr_close_fn = std::int32_t (*)(hostfxr_handle);
using load_assembly_fn = std::int32_t (*)(const char_t*, void*, void*);
using get_function_pointer_fn = std::int32_t (*)(const char_t*, const char_t*, const char_t*,
                                                 void*, void*, void**);

constexpr std::int32_t kDelegateGetFunctionPointer = 6;
constexpr std::int32_t kDelegateLoadAssembly = 7;

std::basic_string<char_t> ToCharT(const std::filesystem::path& path) {
#if defined(_WIN32)
    return path.wstring();
#else
    return path.string();
#endif
}

std::basic_string<char_t> ToCharT(const char* text) {
#if defined(_WIN32)
    std::basic_string<char_t> result;
    while (*text) {
        result.push_back(static_cast<char_t>(*text++));
    }
    return result;
#else
    return std::string(text);
#endif
}

std::filesystem::path GetExeDirectory() {
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (length == 0) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(buffer).parent_path();
#else
    char buffer[4096] = {};
    const ssize_t length = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length <= 0) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(std::string(buffer, static_cast<std::size_t>(length)))
        .parent_path();
#endif
}

// バージョンフォルダ名（例: 8.0.34）を数値比較できる形にする。
std::vector<int> ParseVersion(const std::string& text) {
    std::vector<int> parts;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t dot = text.find('.', start);
        const std::string part = text.substr(start, dot == std::string::npos ? dot : dot - start);
        try {
            parts.push_back(std::stoi(part));
        } catch (...) {
            parts.push_back(0);
        }
        if (dot == std::string::npos) {
            break;
        }
        start = dot + 1;
    }
    return parts;
}

std::filesystem::path FindHostfxrInRoot(const std::filesystem::path& dotnetRoot) {
    const std::filesystem::path fxrDir = dotnetRoot / "host" / "fxr";
    std::error_code error;
    if (!std::filesystem::is_directory(fxrDir, error)) {
        return {};
    }
    std::filesystem::path best;
    std::vector<int> bestVersion;
    for (const auto& entry : std::filesystem::directory_iterator(fxrDir, error)) {
        if (!entry.is_directory()) {
            continue;
        }
#if defined(_WIN32)
        const std::filesystem::path candidate = entry.path() / "hostfxr.dll";
#else
        const std::filesystem::path candidate = entry.path() / "libhostfxr.so";
#endif
        if (!std::filesystem::exists(candidate)) {
            continue;
        }
        const std::vector<int> version = ParseVersion(entry.path().filename().string());
        if (best.empty() || version > bestVersion) {
            best = candidate;
            bestVersion = version;
        }
    }
    return best;
}

// 環境変数をパスとして取得する（未設定なら空）。getenv は MSVC の SDL チェックで
// エラーになるため、Windows では GetEnvironmentVariableW を使う。
std::filesystem::path GetEnvPath(const char* name) {
#if defined(_WIN32)
    std::wstring wideName;
    for (const char* p = name; *p; ++p) {
        wideName.push_back(static_cast<wchar_t>(*p));
    }
    wchar_t buffer[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(wideName.c_str(), buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return {};
    }
    return std::filesystem::path(buffer);
#else
    const char* value = std::getenv(name);
    return value ? std::filesystem::path(value) : std::filesystem::path{};
#endif
}

std::filesystem::path FindHostfxr() {
    const std::filesystem::path exeDir = GetExeDirectory();
    // 自己完結配置（exeの隣にランタイムがある場合）を優先する。
#if defined(_WIN32)
    if (std::filesystem::exists(exeDir / "hostfxr.dll")) {
        return exeDir / "hostfxr.dll";
    }
#else
    if (std::filesystem::exists(exeDir / "libhostfxr.so")) {
        return exeDir / "libhostfxr.so";
    }
#endif
    if (const std::filesystem::path envRoot = GetEnvPath("DOTNET_ROOT"); !envRoot.empty()) {
        std::filesystem::path found = FindHostfxrInRoot(envRoot);
        if (!found.empty()) {
            return found;
        }
    }
#if defined(_WIN32)
    std::vector<std::filesystem::path> roots;
    if (const std::filesystem::path programFiles = GetEnvPath("ProgramW6432");
        !programFiles.empty()) {
        roots.push_back(programFiles / "dotnet");
    }
    if (const std::filesystem::path programFiles = GetEnvPath("ProgramFiles");
        !programFiles.empty()) {
        roots.push_back(programFiles / "dotnet");
    }
    roots.push_back(std::filesystem::path(L"C:\\Program Files\\dotnet"));
    for (const std::filesystem::path& root : roots) {
        std::filesystem::path found = FindHostfxrInRoot(root);
        if (!found.empty()) {
            return found;
        }
    }
#else
    for (const char* root : {"/usr/share/dotnet", "/usr/lib/dotnet", "/usr/local/share/dotnet"}) {
        std::filesystem::path found = FindHostfxrInRoot(root);
        if (!found.empty()) {
            return found;
        }
    }
    if (const std::filesystem::path home = GetEnvPath("HOME"); !home.empty()) {
        std::filesystem::path found = FindHostfxrInRoot(home / ".dotnet");
        if (!found.empty()) {
            return found;
        }
    }
#endif
    return {};
}

void* LoadLibraryAt(const std::filesystem::path& path) {
#if defined(_WIN32)
    return static_cast<void*>(LoadLibraryW(path.wstring().c_str()));
#else
    return dlopen(path.string().c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void* GetSymbol(void* library, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(
        GetProcAddress(static_cast<HMODULE>(library), name));
#else
    return dlsym(library, name);
#endif
}

// マネージド側 Host の関数ポインタ群。
struct HostFunctions {
    void (MUDX_CDECL* Initialize)(NativeApiTable*) = nullptr;
    int (MUDX_CDECL* CompileScripts)(const char*, const char*) = nullptr;
    int (MUDX_CDECL* LoadScripts)(const char*) = nullptr;
    int (MUDX_CDECL* CreateBehaviour)(std::uint32_t, const char*) = nullptr;
    int (MUDX_CDECL* CallStart)(int) = nullptr;
    int (MUDX_CDECL* CallUpdate)(int, float) = nullptr;
    int (MUDX_CDECL* CallCollision)(int, std::uint32_t, int) = nullptr;
    int (MUDX_CDECL* CallUiClick)(int, std::uint32_t) = nullptr;
    void (MUDX_CDECL* DestroyBehaviour)(int) = nullptr;
    void (MUDX_CDECL* UnloadScripts)() = nullptr;
};

struct RuntimeHost {
    bool initialized = false;
    bool failed = false;
    hostfxr_handle context = nullptr;
    HostFunctions host;

    bool EnsureInitialized() {
        if (initialized) {
            return true;
        }
        if (failed) {
            return false;
        }
        if (!Initialize()) {
            failed = true;
            return false;
        }
        initialized = true;
        return true;
    }

    bool Initialize() {
        const std::filesystem::path exeDir = GetExeDirectory();
        const std::filesystem::path runtimeConfig = exeDir / "MuDX.Scripting.runtimeconfig.json";
        const std::filesystem::path scriptingAssembly = exeDir / "MuDX.Scripting.dll";
        if (!std::filesystem::exists(runtimeConfig) || !std::filesystem::exists(scriptingAssembly)) {
            Core::LogError(
                "Scripting files (MuDX.Scripting.dll) not found next to the executable. "
                "Build the MuDX.Scripting project so its output is copied beside the exe.");
            return false;
        }
        const std::filesystem::path hostfxrPath = FindHostfxr();
        if (hostfxrPath.empty()) {
            Core::LogError(
                ".NET runtime not found. Install the .NET 8 or later runtime from "
                "https://dotnet.microsoft.com/download/dotnet to run C# scripts.");
            return false;
        }
        void* library = LoadLibraryAt(hostfxrPath);
        if (!library) {
            Core::LogError("Failed to load hostfxr for C# scripting.");
            return false;
        }
        const auto initializeFn = reinterpret_cast<hostfxr_initialize_for_runtime_config_fn>(
            GetSymbol(library, "hostfxr_initialize_for_runtime_config"));
        const auto getDelegateFn = reinterpret_cast<hostfxr_get_runtime_delegate_fn>(
            GetSymbol(library, "hostfxr_get_runtime_delegate"));
        if (!initializeFn || !getDelegateFn) {
            Core::LogError("hostfxr is missing required entry points.");
            return false;
        }
        const std::basic_string<char_t> runtimeConfigText = ToCharT(runtimeConfig);
        const std::int32_t initResult = initializeFn(runtimeConfigText.c_str(), nullptr, &context);
        if (initResult != 0 || !context) {
            Core::LogError(
                ".NET runtime initialization failed. Install the .NET 8 or later runtime from "
                "https://dotnet.microsoft.com/download/dotnet to run C# scripts.");
            return false;
        }
        // MuDX.Scripting は既定ロードコンテキストへ読み込む。
        // （load_assembly_and_get_function_pointer は分離コンテキストに入るため、
        //   スクリプト側の型同一性が崩れてしまう）
        load_assembly_fn loadAssemblyFn = nullptr;
        get_function_pointer_fn getFunctionPointerFn = nullptr;
        const std::int32_t loadDelegateResult =
            getDelegateFn(context, kDelegateLoadAssembly,
                          reinterpret_cast<void**>(&loadAssemblyFn));
        const std::int32_t getPointerDelegateResult =
            getDelegateFn(context, kDelegateGetFunctionPointer,
                          reinterpret_cast<void**>(&getFunctionPointerFn));
        if (loadDelegateResult != 0 || !loadAssemblyFn || getPointerDelegateResult != 0 ||
            !getFunctionPointerFn) {
            Core::LogError("Failed to obtain the .NET assembly loader delegates.");
            return false;
        }
        const std::basic_string<char_t> assemblyText = ToCharT(scriptingAssembly);
        if (loadAssemblyFn(assemblyText.c_str(), nullptr, nullptr) != 0) {
            Core::LogError("Failed to load MuDX.Scripting.dll into the .NET runtime.");
            return false;
        }

        const std::basic_string<char_t> typeName = ToCharT("MuDX.Scripting.Host, MuDX.Scripting");
        const auto loadMethod = [&](const char* methodName, void** outPointer) {
            const std::basic_string<char_t> methodText = ToCharT(methodName);
            const std::int32_t result = getFunctionPointerFn(
                typeName.c_str(), methodText.c_str(),
                reinterpret_cast<const char_t*>(static_cast<std::intptr_t>(-1)), nullptr, nullptr,
                outPointer);
            return result == 0 && *outPointer != nullptr;
        };
        bool ok = true;
        ok = loadMethod("Initialize", reinterpret_cast<void**>(&host.Initialize)) && ok;
        ok = loadMethod("CompileScripts", reinterpret_cast<void**>(&host.CompileScripts)) && ok;
        ok = loadMethod("LoadScripts", reinterpret_cast<void**>(&host.LoadScripts)) && ok;
        ok = loadMethod("CreateBehaviour", reinterpret_cast<void**>(&host.CreateBehaviour)) && ok;
        ok = loadMethod("CallStart", reinterpret_cast<void**>(&host.CallStart)) && ok;
        ok = loadMethod("CallUpdate", reinterpret_cast<void**>(&host.CallUpdate)) && ok;
        ok = loadMethod("CallCollision", reinterpret_cast<void**>(&host.CallCollision)) && ok;
        ok = loadMethod("CallUiClick", reinterpret_cast<void**>(&host.CallUiClick)) && ok;
        ok = loadMethod("DestroyBehaviour", reinterpret_cast<void**>(&host.DestroyBehaviour)) && ok;
        ok = loadMethod("UnloadScripts", reinterpret_cast<void**>(&host.UnloadScripts)) && ok;
        if (!ok) {
            Core::LogError("Failed to load MuDX.Scripting entry points.");
            return false;
        }

        static NativeApiTable table = MakeNativeApiTable();
        host.Initialize(&table);
        Core::LogInfo("C# scripting runtime initialized");
        return true;
    }
};

RuntimeHost& GetRuntimeHost() {
    static RuntimeHost host;
    return host;
}

std::string PathToUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path PathFromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

std::uint64_t HashSources(const std::vector<std::filesystem::path>& paths) {
    // FNV-1a（パスと内容）でコンパイル要否を判定する。
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&hash](const char* data, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) {
            hash ^= static_cast<unsigned char>(data[i]);
            hash *= 1099511628211ull;
        }
    };
    for (const std::filesystem::path& path : paths) {
        const std::string pathText = PathToUtf8(path);
        mix(pathText.data(), pathText.size());
        std::ifstream stream(path, std::ios::binary);
        const std::string content((std::istreambuf_iterator<char>(stream)),
                                  std::istreambuf_iterator<char>());
        mix(content.data(), content.size());
    }
    return hash;
}

} // namespace

struct ScriptSystem::Impl {
    struct Instance {
        std::uint32_t entityId = 0;
        int handle = -1;
        bool disabled = false;
    };

    Mode mode = Mode::CompileSources;
    std::wstring assetBaseDirectory;
    Scene* scene = nullptr;
    AudioSystem* audio = nullptr;
    ParticleSystem* particles = nullptr;
    AnimationSystem* animation = nullptr;
    ScreenUiSystem* screenUi = nullptr;
    std::vector<Instance> instances;
    std::vector<std::uint32_t> pendingDestroy;
    std::string pendingSceneLoad;
    bool hasPendingSceneLoad = false;
    std::uint64_t lastCompileHash = 0;
    bool scriptsLoaded = false;

    std::filesystem::path AssetBasePath() const {
        return std::filesystem::path(assetBaseDirectory);
    }

    std::filesystem::path CompiledAssemblyPath() const {
        return AssetBasePath() / "GameScripts.dll";
    }

    std::filesystem::path ResolveScriptPath(const std::string& relativePath) const {
        const std::filesystem::path relative = PathFromUtf8(relativePath);
        if (relative.is_absolute() || assetBaseDirectory.empty()) {
            return relative;
        }
        return AssetBasePath() / relative;
    }

    Instance* FindInstance(std::uint32_t entityId) {
        for (Instance& instance : instances) {
            if (instance.entityId == entityId) {
                return &instance;
            }
        }
        return nullptr;
    }

    std::vector<std::filesystem::path> CollectScriptFiles(Scene& targetScene, bool& outHasMissing) {
        outHasMissing = false;
        std::vector<std::filesystem::path> files;
        for (const Entity& entity : targetScene.GetEntities()) {
            if (!entity.script || entity.script->scriptPath.empty()) {
                continue;
            }
            const std::filesystem::path path = ResolveScriptPath(entity.script->scriptPath);
            if (!std::filesystem::exists(path)) {
                Core::LogError("Script file not found (" + entity.name + "): " +
                               entity.script->scriptPath);
                outHasMissing = true;
                continue;
            }
            if (std::find(files.begin(), files.end(), path) == files.end()) {
                files.push_back(path);
            }
        }
        return files;
    }

    bool Compile(Scene& targetScene, bool failOnMissing) {
        bool hasMissing = false;
        const std::vector<std::filesystem::path> files =
            CollectScriptFiles(targetScene, hasMissing);
        if (hasMissing && failOnMissing) {
            return false;
        }
        return CompileFiles(files);
    }

    bool CompileFiles(const std::vector<std::filesystem::path>& files) {
        RuntimeHost& runtime = GetRuntimeHost();
        if (!runtime.EnsureInitialized()) {
            return false;
        }
        if (files.empty()) {
            return true; // スクリプトなし（コンパイル不要）
        }
        const std::filesystem::path outputPath = CompiledAssemblyPath();
        const std::uint64_t hash = HashSources(files);
        if (hash == lastCompileHash && std::filesystem::exists(outputPath)) {
            return true;
        }
        std::string fileList;
        for (const std::filesystem::path& path : files) {
            if (!fileList.empty()) {
                fileList += '\n';
            }
            fileList += PathToUtf8(path);
        }
        const std::string outputText = PathToUtf8(outputPath);
        const int result = runtime.host.CompileScripts(fileList.c_str(), outputText.c_str());
        if (result != 0) {
            Core::LogError("C# script compilation failed; scripts are disabled.");
            return false;
        }
        lastCompileHash = hash;
        return true;
    }

    void EnsureInstances() {
        RuntimeHost& runtime = GetRuntimeHost();
        if (!scriptsLoaded || !scene) {
            return;
        }
        std::vector<std::uint32_t> ids;
        for (const Entity& entity : scene->GetEntities()) {
            if (entity.script && !entity.script->scriptPath.empty() && !FindInstance(entity.id)) {
                ids.push_back(entity.id);
            }
        }
        for (std::uint32_t id : ids) {
            Entity* entity = scene->FindEntity(id);
            if (!entity) {
                continue;
            }
            // ソースからコンパイルする場合は、ファイルがないスクリプトは付けない
            // （不足はコンパイル時にログ済み）。Playerでは .cs が無くて正常。
            if (mode == Mode::CompileSources &&
                !std::filesystem::exists(ResolveScriptPath(entity->script->scriptPath))) {
                Instance instance;
                instance.entityId = id;
                instance.disabled = true;
                instances.push_back(instance);
                continue;
            }
            const std::string className =
                PathToUtf8(PathFromUtf8(entity->script->scriptPath).stem());
            const int handle = runtime.host.CreateBehaviour(id, className.c_str());
            Instance instance;
            instance.entityId = id;
            instance.handle = handle;
            instance.disabled = handle < 0;
            instances.push_back(instance);
            if (handle >= 0) {
                if (runtime.host.CallStart(handle) != 0) {
                    instances.back().disabled = true;
                }
            }
        }
        ProcessPendingDestroy();
    }

    void ProcessPendingDestroy() {
        if (!scene || pendingDestroy.empty()) {
            return;
        }
        RuntimeHost& runtime = GetRuntimeHost();
        for (std::uint32_t id : pendingDestroy) {
            scene->DestroyEntity(id);
        }
        pendingDestroy.clear();
        std::erase_if(instances, [this, &runtime](const Instance& instance) {
            if (scene->FindEntity(instance.entityId)) {
                return false;
            }
            if (instance.handle >= 0 && runtime.initialized) {
                runtime.host.DestroyBehaviour(instance.handle);
            }
            return true;
        });
    }

    void SetContext(const Platform::Input* input) {
        g_context.scene = scene;
        g_context.audio = audio;
        g_context.particles = particles;
        g_context.animation = animation;
        g_context.screenUi = screenUi;
        g_context.input = input;
        g_context.pendingDestroy = &pendingDestroy;
        g_context.pendingSceneLoad = &pendingSceneLoad;
        g_context.hasPendingSceneLoad = &hasPendingSceneLoad;
    }
};

ScriptSystem::ScriptSystem() : m_impl(std::make_unique<Impl>()) {}

ScriptSystem::~ScriptSystem() = default;

void ScriptSystem::SetMode(Mode mode) {
    m_impl->mode = mode;
}

void ScriptSystem::SetAudioSystem(AudioSystem* audio) {
    m_impl->audio = audio;
}

void ScriptSystem::SetParticleSystem(ParticleSystem* particles) {
    m_impl->particles = particles;
}

void ScriptSystem::SetAnimationSystem(AnimationSystem* animation) {
    m_impl->animation = animation;
}

void ScriptSystem::SetScreenUiSystem(ScreenUiSystem* screenUi) {
    m_impl->screenUi = screenUi;
}

void ScriptSystem::SetAssetBaseDirectory(const std::wstring& directory) {
    m_impl->assetBaseDirectory = directory;
}

std::wstring ScriptSystem::GetCompiledAssemblyPath() const {
    return m_impl->CompiledAssemblyPath().wstring();
}

bool ScriptSystem::CompileScripts(Scene& scene) {
    m_impl->scene = &scene;
    m_impl->SetContext(nullptr);
    return m_impl->Compile(scene, true);
}

bool ScriptSystem::CompileScriptPaths(const std::vector<std::string>& relativePaths) {
    m_impl->SetContext(nullptr);
    std::vector<std::filesystem::path> files;
    for (const std::string& relativePath : relativePaths) {
        const std::filesystem::path path = m_impl->ResolveScriptPath(relativePath);
        if (!std::filesystem::exists(path)) {
            Core::LogError("Script file not found: " + relativePath);
            return false;
        }
        if (std::find(files.begin(), files.end(), path) == files.end()) {
            files.push_back(path);
        }
    }
    return m_impl->CompileFiles(files);
}

bool ScriptSystem::ConsumeSceneLoadRequest(std::string& outPath) {
    if (!m_impl->hasPendingSceneLoad) {
        return false;
    }
    outPath = m_impl->pendingSceneLoad;
    m_impl->pendingSceneLoad.clear();
    m_impl->hasPendingSceneLoad = false;
    return true;
}

void ScriptSystem::Start(Scene& scene, const Platform::Input* input) {
    Stop();
    m_impl->scene = &scene;
    m_impl->SetContext(input);

    RuntimeHost& runtime = GetRuntimeHost();
    if (!runtime.EnsureInitialized()) {
        return;
    }

    bool hasScripts = false;
    for (const Entity& entity : scene.GetEntities()) {
        if (entity.script && !entity.script->scriptPath.empty()) {
            hasScripts = true;
            break;
        }
    }
    if (!hasScripts) {
        return;
    }

    if (m_impl->mode == Mode::CompileSources) {
        if (!m_impl->Compile(scene, false)) {
            return;
        }
    }
    const std::filesystem::path assemblyPath = m_impl->CompiledAssemblyPath();
    if (!std::filesystem::exists(assemblyPath)) {
        Core::LogError("Compiled script assembly not found: GameScripts.dll");
        return;
    }
    const std::string assemblyText = PathToUtf8(assemblyPath);
    if (runtime.host.LoadScripts(assemblyText.c_str()) != 0) {
        return;
    }
    m_impl->scriptsLoaded = true;
    m_impl->EnsureInstances();
    Core::LogInfo("ScriptSystem started");
}

void ScriptSystem::Update(Scene& scene, float deltaTime, const Platform::Input& input) {
    if (!m_impl->scriptsLoaded) {
        return;
    }
    m_impl->scene = &scene;
    m_impl->SetContext(&input);
    m_impl->EnsureInstances();

    RuntimeHost& runtime = GetRuntimeHost();
    std::vector<std::uint32_t> ids;
    for (const Impl::Instance& instance : m_impl->instances) {
        ids.push_back(instance.entityId);
    }
    for (std::uint32_t id : ids) {
        Impl::Instance* instance = m_impl->FindInstance(id);
        if (!instance || instance->disabled || instance->handle < 0) {
            continue;
        }
        if (runtime.host.CallUpdate(instance->handle, deltaTime) != 0) {
            instance->disabled = true;
        }
    }
    m_impl->ProcessPendingDestroy();
}

void ScriptSystem::DispatchCollisions(Scene& scene) {
    if (!m_impl->scriptsLoaded) {
        return;
    }
    m_impl->scene = &scene;
    RuntimeHost& runtime = GetRuntimeHost();
    for (const CollisionEvent& event : scene.GetCollisionEvents()) {
        if (Impl::Instance* instance = m_impl->FindInstance(event.entityA);
            instance && !instance->disabled && instance->handle >= 0) {
            if (runtime.host.CallCollision(instance->handle, event.entityB,
                                           event.isTrigger ? 1 : 0) != 0) {
                instance->disabled = true;
            }
        }
        if (Impl::Instance* instance = m_impl->FindInstance(event.entityB);
            instance && !instance->disabled && instance->handle >= 0) {
            if (runtime.host.CallCollision(instance->handle, event.entityA,
                                           event.isTrigger ? 1 : 0) != 0) {
                instance->disabled = true;
            }
        }
    }
    m_impl->ProcessPendingDestroy();
}

void ScriptSystem::DispatchUiClicks(Scene& scene,
                                    const std::vector<std::uint32_t>& clickedButtonIds) {
    if (!m_impl->scriptsLoaded || clickedButtonIds.empty()) {
        return;
    }
    m_impl->scene = &scene;
    // クリック通知はステップ外（フレーム処理）から呼ばれるため、通知中の
    // ネイティブAPIが古いコンテキストを見ないよう現在のシーンで張り直す。
    m_impl->SetContext(g_context.input);
    RuntimeHost& runtime = GetRuntimeHost();
    // クリックは全スクリプトへ通知する（ボタン名で振り分ける想定）。
    // 通知中にスクリプトがエンティティを削除しても安全なよう、ID列で回す。
    std::vector<std::uint32_t> ids;
    for (const Impl::Instance& instance : m_impl->instances) {
        ids.push_back(instance.entityId);
    }
    for (const std::uint32_t buttonId : clickedButtonIds) {
        for (const std::uint32_t id : ids) {
            Impl::Instance* instance = m_impl->FindInstance(id);
            if (!instance || instance->disabled || instance->handle < 0) {
                continue;
            }
            if (runtime.host.CallUiClick(instance->handle, buttonId) != 0) {
                instance->disabled = true;
            }
        }
    }
    m_impl->ProcessPendingDestroy();
}

void ScriptSystem::Stop() {
    RuntimeHost& runtime = GetRuntimeHost();
    if (m_impl->scriptsLoaded && runtime.initialized) {
        runtime.host.UnloadScripts();
    }
    m_impl->scriptsLoaded = false;
    m_impl->instances.clear();
    m_impl->pendingDestroy.clear();
    m_impl->pendingSceneLoad.clear();
    m_impl->hasPendingSceneLoad = false;
    m_impl->scene = nullptr;
    g_context = ScriptContext{};
}

} // namespace MuDX::Engine
