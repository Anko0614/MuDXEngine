#include "ScriptSystem.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <tuple>
#include <vector>

#include "../Core/Log.h"
#include "../Core/Math.h"

#define SOL_ALL_SAFETIES_ON 1
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <sol/sol.hpp>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace MuDX::Engine {

namespace {

constexpr float kDegToRad = 3.14159265f / 180.0f;
constexpr float kRadToDeg = 180.0f / 3.14159265f;

} // namespace

struct ScriptSystem::Impl {
    // Luaへ渡すエンティティ参照。IDで毎回解決するため、削除後も安全に無効化できる。
    struct EntityHandle {
        Impl* impl = nullptr;
        std::uint32_t id = 0;

        Entity* Resolve() const {
            return impl && impl->scene ? impl->scene->FindEntity(id) : nullptr;
        }
    };

    struct Instance {
        std::uint32_t entityId = 0;
        sol::environment env;
        bool disabled = false;
    };

    std::unique_ptr<sol::state> lua;
    Scene* scene = nullptr;
    const Platform::Input* input = nullptr;
    std::wstring assetBaseDirectory;
    std::vector<Instance> instances;
    std::vector<std::uint32_t> pendingDestroy;

    std::wstring ResolveScriptPath(const std::string& relativePath) const {
        const std::filesystem::path relative =
            std::filesystem::path(std::u8string(relativePath.begin(), relativePath.end()));
        if (relative.is_absolute() || assetBaseDirectory.empty()) {
            return relative.wstring();
        }
        return (std::filesystem::path(assetBaseDirectory) / relative).wstring();
    }

    Instance* FindInstance(std::uint32_t entityId) {
        for (Instance& instance : instances) {
            if (instance.entityId == entityId) {
                return &instance;
            }
        }
        return nullptr;
    }

    void LogScriptError(const Entity& entity, const sol::error& error) {
        Core::LogError("Script error (" + entity.name + "): " + error.what());
    }

    // スクリプトの関数を安全に呼ぶ。エラー時はそのスクリプトを無効化する。
    template <typename... Args>
    void CallScriptFunction(Instance& instance, const char* functionName, Args&&... args) {
        if (instance.disabled) {
            return;
        }
        Entity* entity = scene ? scene->FindEntity(instance.entityId) : nullptr;
        if (!entity) {
            return;
        }
        sol::protected_function function = instance.env[functionName];
        if (!function.valid()) {
            return;
        }
        sol::protected_function_result result = function(std::forward<Args>(args)...);
        if (!result.valid()) {
            sol::error error = result;
            LogScriptError(*entity, error);
            instance.disabled = true;
        }
    }

    void LoadInstance(Entity& entity) {
        // 実行中にエンティティ一覧が変わっても安全なよう、名前とIDを先に控える。
        const std::uint32_t entityId = entity.id;
        const std::string entityName = entity.name;
        const std::string scriptPath = entity.script->scriptPath;

        Instance instance;
        instance.entityId = entityId;
        instance.env = sol::environment(*lua, sol::create, lua->globals());
        instance.env["self"] = EntityHandle{this, entityId};

        // 日本語パスでも読めるよう、ファイルは自前で読み込んでLuaへ渡す。
        const std::wstring path = ResolveScriptPath(scriptPath);
        std::ifstream stream(std::filesystem::path(path), std::ios::binary);
        if (!stream) {
            Core::LogError("Script file not found (" + entityName + "): " + scriptPath);
            instance.disabled = true;
            instances.push_back(std::move(instance));
            return;
        }
        const std::string source((std::istreambuf_iterator<char>(stream)),
                                 std::istreambuf_iterator<char>());
        sol::load_result loaded = lua->load(source, "@" + scriptPath);
        if (!loaded.valid()) {
            sol::error error = loaded;
            Core::LogError("Script error (" + entityName + "): " + error.what());
            instance.disabled = true;
            instances.push_back(std::move(instance));
            return;
        }
        sol::protected_function chunk = loaded;
        sol::set_environment(instance.env, chunk);
        sol::protected_function_result result = chunk();
        instances.push_back(std::move(instance));
        if (!result.valid()) {
            sol::error error = result;
            Core::LogError("Script error (" + entityName + "): " + error.what());
            instances.back().disabled = true;
            return;
        }
        CallScriptFunction(instances.back(), "on_start");
    }

    // スクリプト付きエンティティのインスタンスを用意する（実行中に増えた分も含む）。
    void EnsureInstances() {
        if (!lua || !scene) {
            return;
        }
        // エンティティ一覧のコピーに対して処理する（on_start内での生成・削除に備える）。
        std::vector<std::uint32_t> ids;
        for (const Entity& entity : scene->GetEntities()) {
            if (entity.script && !entity.script->scriptPath.empty() &&
                !FindInstance(entity.id)) {
                ids.push_back(entity.id);
            }
        }
        for (std::uint32_t id : ids) {
            if (Entity* entity = scene->FindEntity(id)) {
                LoadInstance(*entity);
            }
        }
        ProcessPendingDestroy();
    }

    void ProcessPendingDestroy() {
        if (!scene || pendingDestroy.empty()) {
            return;
        }
        for (std::uint32_t id : pendingDestroy) {
            scene->DestroyEntity(id);
        }
        pendingDestroy.clear();
        // 消えたエンティティのインスタンスを取り除く。
        std::erase_if(instances, [this](const Instance& instance) {
            return !scene->FindEntity(instance.entityId);
        });
    }

    bool IsKeyDownByName(const std::string& name) const {
        return QueryKey(name, false);
    }
    bool IsKeyPressedByName(const std::string& name) const {
        return QueryKey(name, true);
    }

    bool QueryKey(const std::string& name, bool pressed) const {
        if (!input) {
            return false;
        }
        using Platform::Key;
        const auto check = [this, pressed](Key key) {
            return pressed ? input->IsKeyPressedStep(key) : input->IsKeyDown(key);
        };
        if (name == "Shift") return check(Key::LeftShift) || check(Key::RightShift);
        if (name == "Ctrl" || name == "Control") return check(Key::LeftControl) || check(Key::RightControl);
        if (name == "Alt") return check(Key::LeftAlt) || check(Key::RightAlt);
        std::optional<Key> key;
        if (name == "Left") key = Key::Left;
        else if (name == "Right") key = Key::Right;
        else if (name == "Up") key = Key::Up;
        else if (name == "Down") key = Key::Down;
        else if (name == "W") key = Key::W;
        else if (name == "A") key = Key::A;
        else if (name == "S") key = Key::S;
        else if (name == "D") key = Key::D;
        else if (name == "Q") key = Key::Q;
        else if (name == "E") key = Key::E;
        else if (name == "R") key = Key::R;
        else if (name == "Space") key = Key::Space;
        else if (name == "Escape") key = Key::Escape;
        else if (name == "Enter") key = Key::Enter;
        else if (name == "Delete") key = Key::Delete;
        else if (name == "1") key = Key::Num1;
        else if (name == "2") key = Key::Num2;
        else if (name == "3") key = Key::Num3;
        else if (name == "F1") key = Key::F1;
        else if (name == "M") key = Key::M;
        return key.has_value() && check(*key);
    }

    bool IsMouseDownByName(const std::string& name) const {
        if (!input) {
            return false;
        }
        if (name == "Left") return input->IsMouseButtonDown(Platform::MouseButton::Left);
        if (name == "Right") return input->IsMouseButtonDown(Platform::MouseButton::Right);
        if (name == "Middle") return input->IsMouseButtonDown(Platform::MouseButton::Middle);
        return false;
    }

    void RegisterBindings() {
        sol::state& state = *lua;
        state.open_libraries(sol::lib::base, sol::lib::math, sol::lib::string,
                             sol::lib::table);

        state.new_usertype<EntityHandle>(
            "Entity",
            "name", sol::property([](const EntityHandle& self) {
                const Entity* entity = self.Resolve();
                return entity ? entity->name : std::string{};
            }),
            "id", sol::property([](const EntityHandle& self) { return self.id; }),
            "is_valid", [](const EntityHandle& self) { return self.Resolve() != nullptr; },
            "get_position", [](const EntityHandle& self) {
                Core::Vec3 position{};
                if (const Entity* entity = self.Resolve()) {
                    position = self.impl->scene->GetWorldPosition(*entity);
                }
                return std::make_tuple(position.x, position.y, position.z);
            },
            "set_position", [](EntityHandle& self, float x, float y, float z) {
                if (Entity* entity = self.Resolve()) {
                    self.impl->scene->SetWorldPosition(*entity, {x, y, z});
                }
            },
            "move", [](EntityHandle& self, float x, float y, float z) {
                if (Entity* entity = self.Resolve()) {
                    self.impl->scene->SetWorldPosition(
                        *entity, self.impl->scene->GetWorldPosition(*entity) + Core::Vec3{x, y, z});
                }
            },
            "get_rotation", [](const EntityHandle& self) {
                Core::Vec3 rotation{};
                if (const Entity* entity = self.Resolve()) {
                    rotation = entity->transform.rotation * kRadToDeg;
                }
                return std::make_tuple(rotation.x, rotation.y, rotation.z);
            },
            "set_rotation", [](EntityHandle& self, float x, float y, float z) {
                if (Entity* entity = self.Resolve()) {
                    entity->transform.rotation = {x * kDegToRad, y * kDegToRad, z * kDegToRad};
                }
            },
            "rotate", [](EntityHandle& self, float x, float y, float z) {
                if (Entity* entity = self.Resolve()) {
                    entity->transform.rotation.x += x * kDegToRad;
                    entity->transform.rotation.y += y * kDegToRad;
                    entity->transform.rotation.z += z * kDegToRad;
                }
            },
            "get_scale", [](const EntityHandle& self) {
                Core::Vec3 scale{1.0f, 1.0f, 1.0f};
                if (const Entity* entity = self.Resolve()) {
                    scale = entity->transform.scale;
                }
                return std::make_tuple(scale.x, scale.y, scale.z);
            },
            "set_scale", [](EntityHandle& self, float x, float y, float z) {
                if (Entity* entity = self.Resolve()) {
                    entity->transform.scale = {x, y, z};
                }
            },
            "set_color", [](EntityHandle& self, float r, float g, float b, float a) {
                if (Entity* entity = self.Resolve()) {
                    if (entity->meshRenderer) {
                        entity->meshRenderer->color = {r, g, b, a};
                    }
                    if (entity->spriteRenderer) {
                        entity->spriteRenderer->color = {r, g, b, a};
                    }
                }
            },
            "get_velocity", [](const EntityHandle& self) {
                Core::Vec3 velocity{};
                if (const Entity* entity = self.Resolve(); entity && entity->rigidbody) {
                    velocity = entity->rigidbody->velocity;
                }
                return std::make_tuple(velocity.x, velocity.y, velocity.z);
            },
            "set_velocity", [](EntityHandle& self, float x, float y, float z) {
                if (Entity* entity = self.Resolve(); entity && entity->rigidbody) {
                    entity->rigidbody->velocity = {x, y, z};
                }
            },
            "add_velocity", [](EntityHandle& self, float x, float y, float z) {
                if (Entity* entity = self.Resolve(); entity && entity->rigidbody) {
                    entity->rigidbody->velocity =
                        entity->rigidbody->velocity + Core::Vec3{x, y, z};
                }
            },
            "destroy", [](EntityHandle& self) {
                if (self.impl) {
                    self.impl->pendingDestroy.push_back(self.id);
                }
            });

        state["log"] = [](const std::string& message) {
            Core::LogInfo("Script: " + message);
        };
        // print もConsoleへ出す（標準出力だけだと気づきにくいため）。
        state["print"] = [](sol::variadic_args args) {
            std::string line;
            for (auto arg : args) {
                if (!line.empty()) {
                    line += "\t";
                }
                try {
                    line += arg.as<std::string>();
                } catch (const std::exception&) {
                    line += "<value>";
                }
            }
            Core::LogInfo("Script: " + line);
        };
        state["find_entity"] = [this](const std::string& name) -> std::optional<EntityHandle> {
            if (scene) {
                for (const Entity& entity : scene->GetEntities()) {
                    if (entity.name == name) {
                        return EntityHandle{this, entity.id};
                    }
                }
            }
            return std::nullopt;
        };
        state["create_entity"] = [this](const std::string& name) -> EntityHandle {
            const std::uint32_t id = scene ? scene->CreateEntity(name).id : 0;
            return EntityHandle{this, id};
        };

        sol::table inputTable = state.create_named_table("input");
        inputTable["is_key_down"] = [this](const std::string& name) {
            return IsKeyDownByName(name);
        };
        inputTable["is_key_pressed"] = [this](const std::string& name) {
            return IsKeyPressedByName(name);
        };
        inputTable["is_mouse_down"] = [this](const std::string& name) {
            return IsMouseDownByName(name);
        };
    }
};

ScriptSystem::ScriptSystem() : m_impl(std::make_unique<Impl>()) {}

ScriptSystem::~ScriptSystem() = default;

void ScriptSystem::SetAssetBaseDirectory(const std::wstring& directory) {
    m_impl->assetBaseDirectory = directory;
}

void ScriptSystem::Start(Scene& scene) {
    Stop();
    m_impl->scene = &scene;
    m_impl->lua = std::make_unique<sol::state>();
    m_impl->RegisterBindings();
    m_impl->EnsureInstances();
    Core::LogInfo("ScriptSystem started");
}

void ScriptSystem::Update(Scene& scene, float deltaTime, const Platform::Input& input) {
    if (!m_impl->lua) {
        return;
    }
    m_impl->scene = &scene;
    m_impl->input = &input;
    m_impl->EnsureInstances();

    // 実行中にインスタンスが増減しても安全なよう、ID一覧に対して処理する。
    std::vector<std::uint32_t> ids;
    for (const Impl::Instance& instance : m_impl->instances) {
        ids.push_back(instance.entityId);
    }
    for (std::uint32_t id : ids) {
        if (Impl::Instance* instance = m_impl->FindInstance(id)) {
            m_impl->CallScriptFunction(*instance, "on_update", deltaTime);
        }
    }
    m_impl->ProcessPendingDestroy();
}

void ScriptSystem::DispatchCollisions(Scene& scene) {
    if (!m_impl->lua) {
        return;
    }
    m_impl->scene = &scene;
    for (const CollisionEvent& event : scene.GetCollisionEvents()) {
        const char* functionName = event.isTrigger ? "on_trigger" : "on_collision";
        if (Impl::Instance* instance = m_impl->FindInstance(event.entityA)) {
            m_impl->CallScriptFunction(*instance, functionName,
                                       Impl::EntityHandle{m_impl.get(), event.entityB});
        }
        if (Impl::Instance* instance = m_impl->FindInstance(event.entityB)) {
            m_impl->CallScriptFunction(*instance, functionName,
                                       Impl::EntityHandle{m_impl.get(), event.entityA});
        }
    }
    m_impl->ProcessPendingDestroy();
}

void ScriptSystem::Stop() {
    m_impl->instances.clear();
    m_impl->pendingDestroy.clear();
    m_impl->lua.reset();
    m_impl->scene = nullptr;
    m_impl->input = nullptr;
}

} // namespace MuDX::Engine
