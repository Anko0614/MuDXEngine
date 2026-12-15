#include "EditorScene.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "../Core/Log.h"

// Dear ImGui（third_party/imgui）。Win32ハンドラはヘッダの指示通り前方宣言する。
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "imgui_internal.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace MuDX::App {

namespace {

constexpr float kDegToRad = 3.14159265f / 180.0f;
constexpr float kRadToDeg = 180.0f / 3.14159265f;

const char* MeshTypeName(Engine::MeshType type) {
    switch (type) {
    case Engine::MeshType::Cube: return "Cube";
    case Engine::MeshType::Plane: return "Plane";
    case Engine::MeshType::Cylinder: return "Cylinder";
    case Engine::MeshType::Sphere: return "Sphere";
    }
    return "Cube";
}

// 日本語フォントを試し、なければ標準フォントを使う。
void LoadEditorFont(ImGuiIO& io) {
    const char* candidates[] = {
        "C:\\Windows\\Fonts\\YuGothM.ttc",
        "C:\\Windows\\Fonts\\meiryo.ttc",
        "C:\\Windows\\Fonts\\msgothic.ttc",
    };
    ImFontConfig config;
    config.Flags |= ImFontFlags_NoLoadError; // 見つからない候補でアサートさせない
    for (const char* path : candidates) {
        if (io.Fonts->AddFontFromFileTTF(path, 16.0f, &config,
                                         io.Fonts->GetGlyphRangesJapanese())) {
            return;
        }
    }
    io.Fonts->AddFontDefault();
}

} // namespace

EditorScene::~EditorScene() {
    if (m_initialized) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
}

bool EditorScene::Initialize(Engine::Engine& engine) {
    m_engine = &engine;

    if (!m_sceneRenderer.Initialize(engine.GetGraphics())) {
        return false;
    }
    m_scene.CreateDefaultScene();
    m_editorCamera.SetPosition({6.0f, 5.0f, -8.0f});
    m_editorCamera.SetYawPitch(-0.64f, -0.46f);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    LoadEditorFont(io);
    ImGui::StyleColorsDark();

    if (!ImGui_ImplWin32_Init(engine.GetWindow().GetHandle())) {
        Core::LogError("ImGui_ImplWin32_Init failed");
        return false;
    }
    if (!ImGui_ImplDX11_Init(engine.GetGraphics().GetDevice(), engine.GetGraphics().GetContext())) {
        Core::LogError("ImGui_ImplDX11_Init failed");
        return false;
    }

    // エディタ表示中だけImGuiへメッセージを渡す。
    engine.GetWindow().SetMessageHook([this](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) -> LRESULT {
        if (!m_active) {
            return 0;
        }
        return ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);
    });

    m_initialized = true;
    Core::LogInfo("EditorScene initialized");
    return true;
}

void EditorScene::SetActive(bool active) {
    m_active = active;
    if (!active) {
        m_wantsKeyboardCapture = false;
    }
}

bool EditorScene::ConsumeBackToMenuRequest() {
    const bool requested = m_backToMenuRequested;
    m_backToMenuRequested = false;
    return requested;
}

void EditorScene::UpdateEditorCamera(float deltaTime) {
    ImGuiIO& io = ImGui::GetIO();
    const bool viewportHovered = !io.WantCaptureMouse;

    // 右マウスドラッグで視点回転。WASD/QEは右ボタン押下中かViewport上でのみ効く。
    if (viewportHovered && ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        const ImVec2 delta = io.MouseDelta;
        m_editorCamera.Rotate(delta.x * 0.005f, -delta.y * 0.005f);
    }
    const bool flyActive = viewportHovered &&
        (ImGui::IsMouseDown(ImGuiMouseButton_Right) || !io.WantCaptureKeyboard);
    if (flyActive) {
        constexpr float kSpeed = 8.0f;
        const Core::Vec3 forward = m_editorCamera.GetForward();
        const Core::Vec3 right = m_editorCamera.GetRight();
        Core::Vec3 move{};
        Platform::Input& input = m_engine->GetInput();
        if (input.IsKeyDown(Platform::Key::W)) move = move + forward;
        if (input.IsKeyDown(Platform::Key::S)) move = move - forward;
        if (input.IsKeyDown(Platform::Key::D)) move = move + right;
        if (input.IsKeyDown(Platform::Key::A)) move = move - right;
        if (input.IsKeyDown(Platform::Key::E)) move.y += 1.0f;
        if (input.IsKeyDown(Platform::Key::Q)) move.y -= 1.0f;
        if (move.Length() > 0.0f) {
            m_editorCamera.Move(move.Normalized() * (kSpeed * deltaTime));
        }
        if (io.MouseWheel != 0.0f) {
            m_editorCamera.Move(forward * (io.MouseWheel * 1.5f));
        }
    }
}

void EditorScene::Update(float deltaTime) {
    if (!m_active) {
        return;
    }
    UpdateEditorCamera(deltaTime);

    // Deleteキーで選択中エンティティを削除する（文字入力中は除く）。
    ImGuiIO& io = ImGui::GetIO();
    if (m_selectedId != 0 && !io.WantCaptureKeyboard &&
        ImGui::IsKeyPressed(ImGuiKey_Delete)) {
        m_scene.DestroyEntity(m_selectedId);
        m_selectedId = 0;
    }
}

void EditorScene::BuildDefaultDockLayout(unsigned int dockspaceId) {
    ImGui::DockBuilderRemoveNode(dockspaceId);
    ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspaceId, ImGui::GetMainViewport()->Size);

    ImGuiID leftId = 0;
    ImGuiID centerId = 0;
    ImGui::DockBuilderSplitNode(dockspaceId, ImGuiDir_Left, 0.20f, &leftId, &centerId);
    ImGuiID rightId = 0;
    ImGui::DockBuilderSplitNode(centerId, ImGuiDir_Right, 0.28f, &rightId, &centerId);
    ImGuiID bottomId = 0;
    ImGui::DockBuilderSplitNode(centerId, ImGuiDir_Down, 0.25f, &bottomId, &centerId);

    ImGui::DockBuilderDockWindow("Hierarchy", leftId);
    ImGui::DockBuilderDockWindow("Inspector", rightId);
    ImGui::DockBuilderDockWindow("Console", bottomId);
    ImGui::DockBuilderFinish(dockspaceId);
}

void EditorScene::DrawMenuBar() {
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("New Scene")) {
                m_scene.CreateDefaultScene();
                m_selectedId = 0;
                Core::LogInfo("Editor: scene reset to default");
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Back to Menu")) {
                m_backToMenuRequested = true;
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("GameObject")) {
            if (ImGui::MenuItem("Create Empty")) {
                Engine::Entity& entity = m_scene.CreateEntity("Entity");
                m_selectedId = entity.id;
            }
            if (ImGui::MenuItem("Create Cube")) {
                Engine::Entity& entity = m_scene.CreateEntity("Cube");
                entity.meshRenderer = Engine::MeshRendererComponent{};
                m_selectedId = entity.id;
            }
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }
}

void EditorScene::DrawHierarchyNode(Engine::Entity& entity) {
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                               ImGuiTreeNodeFlags_SpanAvailWidth;
    if (entity.id == m_selectedId) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }
    bool hasChildren = false;
    for (const Engine::Entity& candidate : m_scene.GetEntities()) {
        if (candidate.parentId == entity.id) {
            hasChildren = true;
            break;
        }
    }
    if (!hasChildren) {
        flags |= ImGuiTreeNodeFlags_Leaf;
    }

    ImGui::PushID(static_cast<int>(entity.id));
    const bool open = ImGui::TreeNodeEx(entity.name.c_str(), flags);
    if (ImGui::IsItemClicked()) {
        m_selectedId = entity.id;
    }
    if (open) {
        for (Engine::Entity& child : m_scene.GetEntities()) {
            if (child.parentId == entity.id) {
                DrawHierarchyNode(child);
            }
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void EditorScene::DrawHierarchyPanel() {
    ImGui::Begin("Hierarchy");
    if (ImGui::Button("+ Add Cube")) {
        Engine::Entity& entity = m_scene.CreateEntity("Cube");
        entity.meshRenderer = Engine::MeshRendererComponent{};
        m_selectedId = entity.id;
    }
    ImGui::SameLine();
    const bool hasSelection = m_selectedId != 0;
    if (ImGui::Button("Delete") && hasSelection) {
        m_scene.DestroyEntity(m_selectedId);
        m_selectedId = 0;
    }
    ImGui::Separator();

    for (Engine::Entity& entity : m_scene.GetEntities()) {
        if (entity.parentId == 0) {
            DrawHierarchyNode(entity);
        }
    }
    ImGui::End();
}

void EditorScene::DrawInspectorPanel() {
    ImGui::Begin("Inspector");
    Engine::Entity* entity = m_scene.FindEntity(m_selectedId);
    if (!entity) {
        ImGui::TextDisabled("No entity selected");
        ImGui::End();
        return;
    }

    // 名前。
    char nameBuffer[128];
    const std::size_t nameLength = std::min(entity->name.size(), sizeof(nameBuffer) - 1);
    std::memcpy(nameBuffer, entity->name.data(), nameLength);
    nameBuffer[nameLength] = '\0';
    if (ImGui::InputText("Name", nameBuffer, sizeof(nameBuffer))) {
        entity->name = nameBuffer;
    }

    // 親。
    const Engine::Entity* parent = m_scene.FindEntity(entity->parentId);
    if (ImGui::BeginCombo("Parent", parent ? parent->name.c_str() : "(None)")) {
        if (ImGui::Selectable("(None)", entity->parentId == 0)) {
            entity->parentId = 0;
        }
        for (const Engine::Entity& candidate : m_scene.GetEntities()) {
            if (candidate.id == entity->id || m_scene.IsDescendantOf(candidate.id, entity->id)) {
                continue;
            }
            ImGui::PushID(static_cast<int>(candidate.id));
            if (ImGui::Selectable(candidate.name.c_str(), entity->parentId == candidate.id)) {
                entity->parentId = candidate.id;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    // Transform。
    if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::DragFloat3("Position", &entity->transform.position.x, 0.05f);
        float rotationDeg[3] = {entity->transform.rotation.x * kRadToDeg,
                                entity->transform.rotation.y * kRadToDeg,
                                entity->transform.rotation.z * kRadToDeg};
        if (ImGui::DragFloat3("Rotation", rotationDeg, 0.5f)) {
            entity->transform.rotation = {rotationDeg[0] * kDegToRad,
                                          rotationDeg[1] * kDegToRad,
                                          rotationDeg[2] * kDegToRad};
        }
        ImGui::DragFloat3("Scale", &entity->transform.scale.x, 0.02f, 0.01f, 100.0f);
    }

    // MeshRenderer。
    if (entity->meshRenderer) {
        if (ImGui::CollapsingHeader("Mesh Renderer", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::BeginCombo("Mesh", MeshTypeName(entity->meshRenderer->mesh))) {
                const Engine::MeshType types[] = {Engine::MeshType::Cube, Engine::MeshType::Plane,
                                                  Engine::MeshType::Cylinder, Engine::MeshType::Sphere};
                for (Engine::MeshType type : types) {
                    if (ImGui::Selectable(MeshTypeName(type), entity->meshRenderer->mesh == type)) {
                        entity->meshRenderer->mesh = type;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::ColorEdit3("Color", &entity->meshRenderer->color.r);
            ImGui::Checkbox("Checker Texture", &entity->meshRenderer->checkerTexture);
            ImGui::DragFloat("UV Repeat", &entity->meshRenderer->uvRepeat, 0.1f, 0.1f, 50.0f);
            if (ImGui::Button("Remove Mesh Renderer")) {
                entity->meshRenderer.reset();
            }
        }
    } else if (ImGui::Button("Add Mesh Renderer")) {
        entity->meshRenderer = Engine::MeshRendererComponent{};
    }

    // Light。
    if (entity->light) {
        if (ImGui::CollapsingHeader("Light", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::ColorEdit3("Light Color", &entity->light->color.r);
            ImGui::DragFloat("Intensity", &entity->light->intensity, 0.02f, 0.0f, 5.0f);
            if (ImGui::Button("Remove Light")) {
                entity->light.reset();
            }
        }
    } else if (ImGui::Button("Add Light")) {
        entity->light = Engine::LightComponent{};
    }

    // Camera。
    if (entity->camera) {
        if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
            float fovDeg = entity->camera->fovY * kRadToDeg;
            if (ImGui::SliderFloat("FOV", &fovDeg, 20.0f, 120.0f)) {
                entity->camera->fovY = fovDeg * kDegToRad;
            }
            bool isMain = entity->camera->isMain;
            if (ImGui::Checkbox("Main Camera", &isMain)) {
                if (isMain) {
                    for (Engine::Entity& other : m_scene.GetEntities()) {
                        if (other.camera) {
                            other.camera->isMain = false;
                        }
                    }
                }
                entity->camera->isMain = isMain;
            }
            if (ImGui::Button("Remove Camera")) {
                entity->camera.reset();
            }
        }
    } else if (ImGui::Button("Add Camera")) {
        entity->camera = Engine::CameraComponent{};
    }

    ImGui::End();
}

void EditorScene::DrawConsolePanel() {
    ImGui::Begin("Console");
    ImGui::Text("FPS %.0f  %.1f ms", m_engine->GetFps(), m_engine->GetFrameTimeMs());
    ImGui::Separator();
    ImGui::BeginChild("LogScroll");
    for (const std::string& line : Core::GetLogLines()) {
        ImGui::TextUnformatted(line.c_str());
    }
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f) {
        ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
    ImGui::End();
}

void EditorScene::Render() {
    if (!m_active) {
        return;
    }

    // 3Dシーンを先に描き、その上にエディタUIを重ねる。
    m_sceneRenderer.Render(m_scene, m_editorCamera, m_selectedId, true);

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    const ImGuiID dockspaceId = ImGui::GetID("MuDXEditorDockSpace");
    ImGui::DockSpaceOverViewport(dockspaceId, ImGui::GetMainViewport(),
                                 ImGuiDockNodeFlags_PassthruCentralNode);
    if (!m_dockLayoutBuilt) {
        // 保存済みレイアウトがなければ（分割もドッキングもない）、既定レイアウトを構築する。
        ImGuiDockNode* node = ImGui::DockBuilderGetNode(dockspaceId);
        if (node && node->ChildNodes[0] == nullptr && node->Windows.empty()) {
            BuildDefaultDockLayout(dockspaceId);
        }
        m_dockLayoutBuilt = true;
    }

    DrawMenuBar();
    DrawHierarchyPanel();
    DrawInspectorPanel();
    DrawConsolePanel();

    // Viewport操作の案内（中央下部）。
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::GetForegroundDrawList()->AddText(
        {viewport->Pos.x + 12.0f, viewport->Pos.y + viewport->Size.y - 24.0f},
        IM_COL32(200, 210, 225, 200),
        "Viewport: Right-drag = Look, WASD/QE = Move, Wheel = Dolly, Esc = Menu");

    m_wantsKeyboardCapture = ImGui::GetIO().WantCaptureKeyboard;

    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
}

} // namespace MuDX::App
