#include "EditorScene.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <shobjidl.h>
#include <wrl/client.h>

#include "../Core/Log.h"

// Dear ImGui（third_party/imgui）。Win32ハンドラはヘッダの指示通り前方宣言する。
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "imgui_internal.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace MuDX::Editor {

namespace {

constexpr float kDegToRad = 3.14159265f / 180.0f;
constexpr float kRadToDeg = 180.0f / 3.14159265f;
constexpr float kEditorFovY = 1.0471975f; // 60度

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

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, result.data(), length);
    result.resize(static_cast<std::size_t>(length - 1));
    return result;
}

std::wstring GetExeDirectory() {
    wchar_t buffer[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    return std::filesystem::path(buffer).parent_path().wstring();
}

// ファイル名として安全な文字列にする（ビルド出力のexe名用）。
std::wstring SanitizeFileName(const std::string& name) {
    std::wstring result;
    for (wchar_t c : Utf8ToWide(name)) {
        if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') ||
            (c >= L'0' && c <= L'9') || c == L'_' || c == L'-' || c >= 0x80) {
            result += c;
        } else {
            result += L'_';
        }
    }
    return result.empty() ? L"MuDXGame" : result;
}

std::wstring ShowFileDialog(HWND owner, bool saveDialog, bool pickFolder,
                            const std::wstring& defaultFileName) {
    Microsoft::WRL::ComPtr<IFileDialog> dialog;
    const CLSID clsid = saveDialog ? CLSID_FileSaveDialog : CLSID_FileOpenDialog;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return {};
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    options |= FOS_FORCEFILESYSTEM;
    if (pickFolder) {
        options |= FOS_PICKFOLDERS;
    }
    if (saveDialog) {
        options |= FOS_OVERWRITEPROMPT;
    }
    dialog->SetOptions(options);

    if (!pickFolder) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"MuDX Scene (*.json)", L"*.json"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
        dialog->SetDefaultExtension(L"json");
    }
    if (!defaultFileName.empty()) {
        dialog->SetFileName(defaultFileName.c_str());
    }

    if (FAILED(dialog->Show(owner))) {
        return {};
    }
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(&item))) {
        return {};
    }
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        return {};
    }
    std::wstring result = path;
    CoTaskMemFree(path);
    return result;
}

bool WriteTextFile(const std::wstring& path, const std::string& text) {
    std::ofstream stream(std::filesystem::path(path), std::ios::binary);
    if (!stream) {
        return false;
    }
    stream << text;
    return stream.good();
}

bool ReadTextFile(const std::wstring& path, std::string& outText) {
    std::ifstream stream(std::filesystem::path(path), std::ios::binary);
    if (!stream) {
        return false;
    }
    outText.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    return true;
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
    m_savedJson = m_scene.Serialize();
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

    engine.GetWindow().SetMessageHook([](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) -> LRESULT {
        return ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);
    });

    m_initialized = true;
    Core::LogInfo("MuDX Editor initialized");
    return true;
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

void EditorScene::PickEntityAtMouse() {
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float width = viewport->Size.x;
    const float height = viewport->Size.y;
    if (width <= 0.0f || height <= 0.0f) {
        return;
    }
    const float ndcX = ((io.MousePos.x - viewport->Pos.x) / width) * 2.0f - 1.0f;
    const float ndcY = 1.0f - ((io.MousePos.y - viewport->Pos.y) / height) * 2.0f;
    const float aspect = width / height;
    const float tanHalf = std::tan(kEditorFovY * 0.5f);

    const Core::Vec3 origin = m_editorCamera.GetPosition();
    const Core::Vec3 forward = m_editorCamera.GetForward();
    const Core::Vec3 right = m_editorCamera.GetRight();
    const Core::Vec3 up = Core::Vec3Cross(forward, right);
    const Core::Vec3 rayDir =
        (forward + right * (ndcX * tanHalf * aspect) + up * (ndcY * tanHalf)).Normalized();

    std::uint32_t bestId = 0;
    float bestT = 1e9f;
    for (const Engine::Entity& entity : m_scene.GetEntities()) {
        if (!entity.meshRenderer) {
            continue;
        }
        const Core::Mat4 world = m_scene.GetWorldMatrix(entity);
        const Core::Vec3 center{world.m[3][0], world.m[3][1], world.m[3][2]};
        const float scaleX = Core::Vec3{world.m[0][0], world.m[0][1], world.m[0][2]}.Length();
        const float scaleY = Core::Vec3{world.m[1][0], world.m[1][1], world.m[1][2]}.Length();
        const float scaleZ = Core::Vec3{world.m[2][0], world.m[2][1], world.m[2][2]}.Length();

        float t = -1.0f;
        if (entity.meshRenderer->mesh == Engine::MeshType::Plane) {
            // 平面との交差で判定する。
            const Core::Vec3 normal =
                Core::Mat4TransformDirection(world, {0.0f, 1.0f, 0.0f}).Normalized();
            const float denom = Core::Vec3Dot(rayDir, normal);
            if (std::abs(denom) > 1e-6f) {
                const float planeT = Core::Vec3Dot(center - origin, normal) / denom;
                if (planeT > 0.0f) {
                    const Core::Vec3 hit = origin + rayDir * planeT;
                    const Core::Vec3 offset = hit - center;
                    const Core::Vec3 rightAxis =
                        Core::Mat4TransformDirection(world, {1.0f, 0.0f, 0.0f}).Normalized();
                    const Core::Vec3 forwardAxis =
                        Core::Mat4TransformDirection(world, {0.0f, 0.0f, 1.0f}).Normalized();
                    if (std::abs(Core::Vec3Dot(offset, rightAxis)) <= 0.5f * scaleX &&
                        std::abs(Core::Vec3Dot(offset, forwardAxis)) <= 0.5f * scaleZ) {
                        t = planeT;
                    }
                }
            }
        } else {
            // 球との交差で判定する（少し大きめの半径で掴みやすくする）。
            const float radius = 0.5f * std::max({scaleX, scaleY, scaleZ}) * 1.3f;
            const Core::Vec3 oc = origin - center;
            const float b = Core::Vec3Dot(oc, rayDir);
            const float c = Core::Vec3Dot(oc, oc) - radius * radius;
            const float discriminant = b * b - c;
            if (discriminant >= 0.0f) {
                const float sphereT = -b - std::sqrt(discriminant);
                if (sphereT > 0.0f) {
                    t = sphereT;
                }
            }
        }

        if (t > 0.0f && t < bestT) {
            bestT = t;
            bestId = entity.id;
        }
    }
    m_selectedId = bestId;
}

void EditorScene::Update(float deltaTime) {
    if (m_playing) {
        m_scene.Update(deltaTime);
        return;
    }

    UpdateEditorCamera(deltaTime);

    ImGuiIO& io = ImGui::GetIO();
    if (!io.WantCaptureMouse && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        PickEntityAtMouse();
    }

    // Deleteキーで選択中エンティティを削除する（文字入力中は除く）。
    if (m_selectedId != 0 && !io.WantCaptureKeyboard &&
        ImGui::IsKeyPressed(ImGuiKey_Delete)) {
        m_scene.DestroyEntity(m_selectedId);
        m_selectedId = 0;
    }
}

void EditorScene::NewScene() {
    m_scene.Clear();
    m_scene.name = "Untitled";

    Engine::Entity& camera = m_scene.CreateEntity("Main Camera");
    camera.transform.position = {0.0f, 3.0f, -8.0f};
    camera.transform.rotation = {0.26f, 0.0f, 0.0f};
    camera.camera = Engine::CameraComponent{1.0471975f, true};

    Engine::Entity& light = m_scene.CreateEntity("Directional Light");
    light.transform.rotation = {0.9f, -0.5f, 0.0f};
    light.light = Engine::LightComponent{};

    Engine::Entity& ground = m_scene.CreateEntity("Ground");
    ground.transform.scale = {20.0f, 1.0f, 20.0f};
    ground.meshRenderer =
        Engine::MeshRendererComponent{Engine::MeshType::Plane, {0.9f, 0.95f, 1.0f, 1.0f}, true, 10.0f};

    m_selectedId = 0;
    m_scenePath.clear();
    m_savedJson = m_scene.Serialize();
    Core::LogInfo("Editor: new scene created");
}

void EditorScene::OpenScene() {
    const std::wstring path =
        ShowFileDialog(m_engine->GetWindow().GetHandle(), false, false, L"");
    if (path.empty()) {
        return;
    }
    std::string text;
    if (!ReadTextFile(path, text) || !m_scene.Deserialize(text)) {
        ShowResult("Open Failed", "Could not load the scene file.");
        return;
    }
    m_scenePath = path;
    m_savedJson = m_scene.Serialize();
    m_selectedId = 0;
    Core::LogInfo("Editor: scene loaded");
}

void EditorScene::SaveScene(bool saveAs) {
    std::wstring path = m_scenePath;
    if (saveAs || path.empty()) {
        path = ShowFileDialog(m_engine->GetWindow().GetHandle(), true, false,
                              SanitizeFileName(m_scene.name) + L".json");
        if (path.empty()) {
            return;
        }
    }
    const std::string text = m_scene.Serialize();
    if (!WriteTextFile(path, text)) {
        ShowResult("Save Failed", "Could not write the scene file.");
        return;
    }
    m_scenePath = path;
    m_savedJson = text;
    Core::LogInfo("Editor: scene saved");
}

void EditorScene::BuildGame() {
    const std::wstring folder =
        ShowFileDialog(m_engine->GetWindow().GetHandle(), false, true, L"");
    if (folder.empty()) {
        return;
    }

    const std::wstring playerSource = GetExeDirectory() + L"\\MuDXPlayer.exe";
    if (!std::filesystem::exists(std::filesystem::path(playerSource))) {
        ShowResult("Build Failed",
                   "MuDXPlayer.exe was not found next to the editor.\n"
                   "Build the whole solution (MuDXPlayer project) first.");
        return;
    }

    const std::wstring scenePath = folder + L"\\scene.json";
    if (!WriteTextFile(scenePath, m_scene.Serialize())) {
        ShowResult("Build Failed", "Could not write scene.json to the output folder.");
        return;
    }

    const std::wstring exePath = folder + L"\\" + SanitizeFileName(m_scene.name) + L".exe";
    if (!CopyFileW(playerSource.c_str(), exePath.c_str(), FALSE)) {
        ShowResult("Build Failed", "Could not copy the player executable.");
        return;
    }

    Core::LogInfo("Editor: game built");
    ShowResult("Build Succeeded",
               "The game was built to the selected folder.\n"
               "Run the .exe there to play. scene.json must stay next to it.");
}

void EditorScene::StartPlay() {
    m_playSnapshot = m_scene.Serialize();
    m_playing = true;
    Core::LogInfo("Editor: play started");
}

void EditorScene::StopPlay() {
    m_scene.Deserialize(m_playSnapshot);
    m_playing = false;
    if (m_selectedId != 0 && !m_scene.FindEntity(m_selectedId)) {
        m_selectedId = 0;
    }
    Core::LogInfo("Editor: play stopped, scene restored");
}

void EditorScene::ShowResult(const std::string& title, const std::string& message) {
    m_popupTitle = title;
    m_popupMessage = message;
    m_popupRequested = true;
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
                NewScene();
            }
            if (ImGui::MenuItem("Open Scene...")) {
                OpenScene();
            }
            if (ImGui::MenuItem("Save Scene")) {
                SaveScene(false);
            }
            if (ImGui::MenuItem("Save Scene As...")) {
                SaveScene(true);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Build Game...")) {
                BuildGame();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Exit")) {
                m_engine->RequestExit();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("GameObject")) {
            if (ImGui::MenuItem("Create Empty")) {
                m_selectedId = m_scene.CreateEntity("Entity").id;
            }
            if (ImGui::MenuItem("Create Cube")) {
                Engine::Entity& entity = m_scene.CreateEntity("Cube");
                entity.meshRenderer = Engine::MeshRendererComponent{};
                m_selectedId = entity.id;
            }
            if (ImGui::MenuItem("Create Sphere")) {
                Engine::Entity& entity = m_scene.CreateEntity("Sphere");
                entity.meshRenderer = Engine::MeshRendererComponent{
                    Engine::MeshType::Sphere, {1.0f, 1.0f, 1.0f, 1.0f}, false, 1.0f};
                m_selectedId = entity.id;
            }
            if (ImGui::MenuItem("Create Cylinder")) {
                Engine::Entity& entity = m_scene.CreateEntity("Cylinder");
                entity.meshRenderer = Engine::MeshRendererComponent{
                    Engine::MeshType::Cylinder, {1.0f, 1.0f, 1.0f, 1.0f}, false, 1.0f};
                m_selectedId = entity.id;
            }
            if (ImGui::MenuItem("Create Plane")) {
                Engine::Entity& entity = m_scene.CreateEntity("Plane");
                entity.meshRenderer = Engine::MeshRendererComponent{
                    Engine::MeshType::Plane, {1.0f, 1.0f, 1.0f, 1.0f}, false, 1.0f};
                m_selectedId = entity.id;
            }
            if (ImGui::MenuItem("Create Camera")) {
                Engine::Entity& entity = m_scene.CreateEntity("Camera");
                entity.camera = Engine::CameraComponent{};
                m_selectedId = entity.id;
            }
            if (ImGui::MenuItem("Create Light")) {
                Engine::Entity& entity = m_scene.CreateEntity("Light");
                entity.light = Engine::LightComponent{};
                m_selectedId = entity.id;
            }
            ImGui::EndMenu();
        }

        ImGui::Separator();
        if (m_playing) {
            if (ImGui::Button("Stop")) {
                StopPlay();
            }
            ImGui::TextColored({0.4f, 1.0f, 0.5f, 1.0f}, "Playing (main camera view)");
        } else {
            if (ImGui::Button("Play")) {
                StartPlay();
            }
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

    char sceneNameBuffer[128];
    const std::size_t sceneNameLength =
        std::min(m_scene.name.size(), sizeof(sceneNameBuffer) - 1);
    std::memcpy(sceneNameBuffer, m_scene.name.data(), sceneNameLength);
    sceneNameBuffer[sceneNameLength] = '\0';
    if (ImGui::InputText("Scene Name", sceneNameBuffer, sizeof(sceneNameBuffer))) {
        m_scene.name = sceneNameBuffer;
    }

    if (ImGui::Button("+ Add Cube")) {
        Engine::Entity& entity = m_scene.CreateEntity("Cube");
        entity.meshRenderer = Engine::MeshRendererComponent{};
        m_selectedId = entity.id;
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete") && m_selectedId != 0) {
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
        ImGui::TextDisabled("Click an entity in the viewport or hierarchy.");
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

    // Rotator。
    if (entity->rotator) {
        if (ImGui::CollapsingHeader("Rotator", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::DragFloat3("Degrees Per Second", &entity->rotator->degreesPerSecond.x, 1.0f);
            if (ImGui::Button("Remove Rotator")) {
                entity->rotator.reset();
            }
        }
    } else if (ImGui::Button("Add Rotator")) {
        entity->rotator = Engine::RotatorComponent{};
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

void EditorScene::DrawResultPopup() {
    if (m_popupRequested) {
        ImGui::OpenPopup("EditorResult");
        m_popupRequested = false;
    }
    if (ImGui::BeginPopupModal("EditorResult", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(m_popupTitle.c_str());
        ImGui::Separator();
        ImGui::TextUnformatted(m_popupMessage.c_str());
        if (ImGui::Button("OK", {120.0f, 0.0f})) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void EditorScene::UpdateWindowTitle() {
    const bool dirty = m_scene.Serialize() != m_savedJson;
    std::string title = "MuDX Editor - " + m_scene.name;
    if (dirty) {
        title += " *";
    }
    if (m_playing) {
        title += " [Playing]";
    }
    if (title != m_lastTitle) {
        m_lastTitle = title;
        m_engine->GetWindow().SetTitle(Utf8ToWide(title));
    }
}

void EditorScene::Render() {
    // 3Dシーンを先に描き、その上にエディタUIを重ねる。
    Core::Mat4 view;
    float fovY = kEditorFovY;
    if (m_playing && m_scene.GetMainCameraView(view, fovY)) {
        m_sceneRenderer.Render(m_scene, view, fovY, 0, false);
    } else {
        m_sceneRenderer.Render(m_scene, m_editorCamera.GetViewMatrix(), kEditorFovY,
                               m_playing ? 0 : m_selectedId, !m_playing);
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    const ImGuiID dockspaceId = ImGui::GetID("MuDXEditorDockSpace");
    ImGui::DockSpaceOverViewport(dockspaceId, ImGui::GetMainViewport(),
                                 ImGuiDockNodeFlags_PassthruCentralNode);
    if (!m_dockLayoutBuilt) {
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
    DrawResultPopup();

    // Viewport操作の案内（中央下部）。
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::GetForegroundDrawList()->AddText(
        {viewport->Pos.x + 12.0f, viewport->Pos.y + viewport->Size.y - 24.0f},
        IM_COL32(200, 210, 225, 200),
        m_playing ? "Playing: main camera view. Press Stop to return to editing."
                  : "Viewport: Left-click = Select, Right-drag = Look, WASD/QE = Move, Wheel = Dolly");

    UpdateWindowTitle();

    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
}

} // namespace MuDX::Editor
