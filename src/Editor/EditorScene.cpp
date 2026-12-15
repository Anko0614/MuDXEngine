#include "EditorScene.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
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
#include "ImGuizmo.h"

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
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, result.data(), length);
    result.resize(static_cast<std::size_t>(length - 1));
    return result;
}

// UTF-8文字列をバッファへコピーする。文字の途中で切れないよう境界で止める
// （壊れたUTF-8は保存時のJSON生成で例外になるため）。
void CopyUtf8Truncated(char* destination, std::size_t destinationSize, const std::string& source) {
    std::size_t length = std::min(source.size(), destinationSize - 1);
    while (length > 0 && length < source.size() &&
           (static_cast<unsigned char>(source[length]) & 0xC0) == 0x80) {
        --length; // 継続バイトの位置では切らない
    }
    std::memcpy(destination, source.data(), length);
    destination[length] = '\0';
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

enum class DialogKind {
    Scene,
    Texture,
    Model,
    Asset,
    Folder,
};

std::wstring ShowFileDialog(HWND owner, bool saveDialog, DialogKind kind,
                            const std::wstring& defaultFileName) {
    Microsoft::WRL::ComPtr<IFileDialog> dialog;
    const CLSID clsid = saveDialog ? CLSID_FileSaveDialog : CLSID_FileOpenDialog;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return {};
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    options |= FOS_FORCEFILESYSTEM;
    if (kind == DialogKind::Folder) {
        options |= FOS_PICKFOLDERS;
    }
    if (saveDialog) {
        options |= FOS_OVERWRITEPROMPT;
    }
    dialog->SetOptions(options);

    if (kind == DialogKind::Scene) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"MuDX Scene (*.json)", L"*.json"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
        dialog->SetDefaultExtension(L"json");
    } else if (kind == DialogKind::Texture) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"Images (*.png;*.jpg;*.jpeg;*.bmp)", L"*.png;*.jpg;*.jpeg;*.bmp"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
    } else if (kind == DialogKind::Model) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"OBJ Model (*.obj)", L"*.obj"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
    } else if (kind == DialogKind::Asset) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"Assets (*.png;*.jpg;*.jpeg;*.bmp;*.obj)", L"*.png;*.jpg;*.jpeg;*.bmp;*.obj"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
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

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) {
        return {};
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, result.data(), length, nullptr, nullptr);
    result.resize(static_cast<std::size_t>(length - 1));
    return result;
}

std::string ToLowerAscii(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

bool HasExtension(const std::string& path, const char* extension) {
    const std::string lower = ToLowerAscii(path);
    const std::string ext = extension;
    return lower.size() >= ext.size() &&
           lower.compare(lower.size() - ext.size(), ext.size(), ext) == 0;
}

bool IsTexturePath(const std::string& path) {
    return HasExtension(path, ".png") || HasExtension(path, ".jpg") ||
           HasExtension(path, ".jpeg") || HasExtension(path, ".bmp");
}

bool IsModelPath(const std::string& path) {
    return HasExtension(path, ".obj");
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
    RefreshAssetBaseDirectory();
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
    // ImGui のキャプチャ判定は今フレームの NewFrame 後の値を読む（1フレーム遅れなし）。
    // キー・マウスの状態そのものは Platform::Input の今フレーム分を使う。
    ImGuiIO& io = ImGui::GetIO();
    Platform::Input& input = m_engine->GetInput();
    const bool viewportHovered = !io.WantCaptureMouse;
    const bool rightHeld = input.IsMouseButtonDown(Platform::MouseButton::Right);
    const bool middleHeld = input.IsMouseButtonDown(Platform::MouseButton::Middle);
    const Core::Vec2 mouseDelta = input.GetMouseDelta();

    // ギズモのモード切替（W/E/R）。右ボタン飛行中と文字入力中は除く。
    if (viewportHovered && !rightHeld && !io.WantCaptureKeyboard) {
        if (input.IsKeyPressed(Platform::Key::W)) m_gizmoOperation = 0;
        if (input.IsKeyPressed(Platform::Key::E)) m_gizmoOperation = 1;
        if (input.IsKeyPressed(Platform::Key::R)) m_gizmoOperation = 2;
    }

    // Unity風: 右マウスを押している間だけ視点回転とWASD/QE移動が効く。
    // 移動量は実フレーム時間で進めるため、描画速度によらず滑らかに動く。
    if (viewportHovered && rightHeld) {
        m_editorCamera.Rotate(mouseDelta.x * 0.005f, -mouseDelta.y * 0.005f);

        const bool fast = input.IsKeyDown(Platform::Key::LeftShift) ||
                          input.IsKeyDown(Platform::Key::RightShift);
        const float speed = fast ? 24.0f : 8.0f;
        const Core::Vec3 forward = m_editorCamera.GetForward();
        const Core::Vec3 right = m_editorCamera.GetRight();
        Core::Vec3 move{};
        if (input.IsKeyDown(Platform::Key::W)) move = move + forward;
        if (input.IsKeyDown(Platform::Key::S)) move = move - forward;
        if (input.IsKeyDown(Platform::Key::D)) move = move + right;
        if (input.IsKeyDown(Platform::Key::A)) move = move - right;
        if (input.IsKeyDown(Platform::Key::E)) move.y += 1.0f;
        if (input.IsKeyDown(Platform::Key::Q)) move.y -= 1.0f;
        if (move.Length() > 0.0f) {
            m_editorCamera.Move(move.Normalized() * (speed * deltaTime));
        }
    } else if (viewportHovered && middleHeld) {
        // 中マウスドラッグで平行移動（パン）。シーンがマウスについてくる向きに動かす。
        // 遠くにいるほど速く動くよう、原点からの距離で速度を調整する。
        const Core::Vec3 forward = m_editorCamera.GetForward();
        const Core::Vec3 right = m_editorCamera.GetRight();
        const Core::Vec3 up = Core::Vec3Cross(forward, right);
        const float distance = m_editorCamera.GetPosition().Length();
        const float panScale = 0.004f + distance * 0.0015f;
        m_editorCamera.Move(right * (-mouseDelta.x * panScale) + up * (mouseDelta.y * panScale));
    }
    // ホイールの前後移動はViewport上ならいつでも効く（ギズモ操作中を除く）。
    const float wheel = input.GetMouseWheelDelta();
    if (viewportHovered && !ImGuizmo::IsUsing() && wheel != 0.0f) {
        m_editorCamera.Move(m_editorCamera.GetForward() * (wheel * 1.5f));
    }
}

void EditorScene::PickEntityAtMouse() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float width = viewport->Size.x;
    const float height = viewport->Size.y;
    if (width <= 0.0f || height <= 0.0f) {
        return;
    }
    const Core::Vec2 mouse = m_engine->GetInput().GetMousePosition();
    const float ndcX = ((mouse.x - viewport->Pos.x) / width) * 2.0f - 1.0f;
    const float ndcY = 1.0f - ((mouse.y - viewport->Pos.y) / height) * 2.0f;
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

void EditorScene::FrameUpdate(float deltaTime) {
    if (!m_initialized) {
        return;
    }

    // ImGuiフレームをここで開始する。この直後に入力を読むことで、
    // キャプチャ判定もキー・マウスも今フレームの値で判定できる。
    // 以前は Render 側で NewFrame していたため、入力判定が1フレーム遅れていた。
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    ImGuizmo::BeginFrame();

    if (m_playing) {
        return;
    }

    UpdateEditorCamera(deltaTime);

    ImGuiIO& io = ImGui::GetIO();
    Platform::Input& input = m_engine->GetInput();
    // ImGuizmo の IsOver/IsUsing は前フレームの描画結果を指すが、
    // ギズモのホバー状態は急には変わらないため実用上問題ない。
    if (!io.WantCaptureMouse && !ImGuizmo::IsOver() && !ImGuizmo::IsUsing() &&
        input.IsMouseButtonPressed(Platform::MouseButton::Left)) {
        PickEntityAtMouse();
    }

    // Deleteキーで選択中エンティティを削除する（文字入力中は除く）。
    if (m_selectedId != 0 && !io.WantCaptureKeyboard &&
        input.IsKeyPressed(Platform::Key::Delete)) {
        m_scene.DestroyEntity(m_selectedId);
        m_selectedId = 0;
    }
}

void EditorScene::Update(float deltaTime) {
    // 固定タイムステップ側はシミュレーション専用。入力処理は FrameUpdate に置く。
    if (m_playing) {
        m_scene.Update(deltaTime);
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
    RefreshAssetBaseDirectory();
    Core::LogInfo("Editor: new scene created");
}

void EditorScene::OpenScene() {
    const std::wstring path =
        ShowFileDialog(m_engine->GetWindow().GetHandle(), false, DialogKind::Scene, L"");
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
    RefreshAssetBaseDirectory();
    Core::LogInfo("Editor: scene loaded");
}

void EditorScene::SaveScene(bool saveAs) {
    std::wstring path = m_scenePath;
    if (saveAs || path.empty()) {
        path = ShowFileDialog(m_engine->GetWindow().GetHandle(), true, DialogKind::Scene,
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
    RefreshAssetBaseDirectory();
    Core::LogInfo("Editor: scene saved");
}

void EditorScene::BuildGame() {
    const std::wstring folder =
        ShowFileDialog(m_engine->GetWindow().GetHandle(), false, DialogKind::Folder, L"");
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

    // シーンが参照するアセットを相対パスを保ってコピーする。
    namespace fs = std::filesystem;
    const fs::path sceneDir(GetSceneDirectory());
    const fs::path outputDir(folder);
    std::set<std::string> assetPaths;
    for (const Engine::Entity& entity : m_scene.GetEntities()) {
        if (entity.meshRenderer) {
            if (!entity.meshRenderer->texturePath.empty()) {
                assetPaths.insert(entity.meshRenderer->texturePath);
            }
            if (!entity.meshRenderer->modelPath.empty()) {
                assetPaths.insert(entity.meshRenderer->modelPath);
            }
        }
    }
    int copiedAssets = 0;
    int failedAssets = 0;
    for (const std::string& relativePath : assetPaths) {
        const fs::path relative(
            std::u8string(relativePath.begin(), relativePath.end()));
        const fs::path source = sceneDir / relative;
        const fs::path destination = outputDir / relative;
        std::error_code error;
        fs::create_directories(destination.parent_path(), error);
        if (CopyFileW(source.wstring().c_str(), destination.wstring().c_str(), FALSE)) {
            ++copiedAssets;
        } else {
            ++failedAssets;
            Core::LogError("Build: asset copy failed: " + relativePath);
        }
    }

    Core::LogInfo("Editor: game built");
    std::string message =
        "The game was built to the selected folder.\n"
        "Run the .exe there to play. scene.json and assets must stay next to it.\n"
        "Assets copied: " +
        std::to_string(copiedAssets);
    if (failedAssets > 0) {
        message += " (failed: " + std::to_string(failedAssets) + ", see Console)";
    }
    ShowResult("Build Succeeded", message);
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

std::wstring EditorScene::GetSceneDirectory() const {
    if (!m_scenePath.empty()) {
        return std::filesystem::path(m_scenePath).parent_path().wstring();
    }
    return GetExeDirectory();
}

void EditorScene::RefreshAssetBaseDirectory() {
    m_sceneRenderer.SetAssetBaseDirectory(GetSceneDirectory());
}

std::string EditorScene::ImportAssetFile(const std::wstring& sourcePath) {
    namespace fs = std::filesystem;
    const fs::path source(sourcePath);
    const fs::path sceneDir(GetSceneDirectory());

    // シーンフォルダ配下なら、そのまま相対パスで参照する。
    std::error_code error;
    const fs::path relative = fs::relative(source, sceneDir, error);
    if (!error && !relative.empty() && relative.native().rfind(L"..", 0) != 0) {
        return WideToUtf8(relative.generic_wstring());
    }

    // 配下でなければ assets/ フォルダへコピーして取り込む。
    const fs::path assetsDir = sceneDir / L"assets";
    fs::create_directories(assetsDir, error);
    fs::path destination = assetsDir / source.filename();
    for (int suffix = 1; fs::exists(destination) &&
                         fs::canonical(destination, error) != fs::canonical(source, error);
         ++suffix) {
        destination = assetsDir / (source.stem().wstring() + L"_" +
                                   std::to_wstring(suffix) + source.extension().wstring());
    }
    if (!CopyFileW(sourcePath.c_str(), destination.wstring().c_str(), FALSE)) {
        ShowResult("Import Failed", "Could not copy the asset file.");
        return {};
    }
    Core::LogInfo("Editor: asset imported");
    return WideToUtf8(fs::relative(destination, sceneDir, error).generic_wstring());
}

void EditorScene::CreateEntityFromAsset(const std::string& relativePath) {
    if (IsModelPath(relativePath)) {
        Engine::Entity& entity = m_scene.CreateEntity("Model");
        entity.meshRenderer = Engine::MeshRendererComponent{
            Engine::MeshType::Custom, {1.0f, 1.0f, 1.0f, 1.0f}, false, 1.0f, {}, relativePath};
        m_selectedId = entity.id;
    } else if (IsTexturePath(relativePath)) {
        Engine::Entity& entity = m_scene.CreateEntity("Cube");
        entity.meshRenderer = Engine::MeshRendererComponent{
            Engine::MeshType::Cube, {1.0f, 1.0f, 1.0f, 1.0f}, false, 1.0f, relativePath, {}};
        m_selectedId = entity.id;
    }
}

void EditorScene::ApplyAssetDrop(const std::string& relativePath, bool createEntity) {
    if (createEntity) {
        CreateEntityFromAsset(relativePath);
        return;
    }
    Engine::Entity* entity = m_scene.FindEntity(m_selectedId);
    if (!entity || !entity->meshRenderer) {
        CreateEntityFromAsset(relativePath);
        return;
    }
    if (IsTexturePath(relativePath)) {
        entity->meshRenderer->texturePath = relativePath;
        entity->meshRenderer->checkerTexture = false;
    } else if (IsModelPath(relativePath)) {
        entity->meshRenderer->mesh = Engine::MeshType::Custom;
        entity->meshRenderer->modelPath = relativePath;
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
    ImGuiID projectId = 0;
    ImGuiID consoleId = 0;
    ImGui::DockBuilderSplitNode(bottomId, ImGuiDir_Left, 0.45f, &projectId, &consoleId);

    ImGui::DockBuilderDockWindow("Hierarchy", leftId);
    ImGui::DockBuilderDockWindow("Inspector", rightId);
    ImGui::DockBuilderDockWindow("Project", projectId);
    ImGui::DockBuilderDockWindow("Console", consoleId);
    ImGui::DockBuilderFinish(dockspaceId);
}

void EditorScene::DrawGizmo() {
    Engine::Entity* entity = m_scene.FindEntity(m_selectedId);
    if (!entity || m_playing) {
        return;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float aspect = viewport->Size.x / viewport->Size.y;
    const Core::Mat4 view = m_editorCamera.GetViewMatrix();
    const Core::Mat4 projection = Core::Mat4PerspectiveFovLH(kEditorFovY, aspect, 0.1f, 200.0f);

    // ImGuizmoは本エンジンと同じ行優先・行ベクトル規約のため、行列をそのまま渡せる。
    Core::Mat4 world = m_scene.GetWorldMatrix(*entity);

    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
    ImGuizmo::SetRect(viewport->Pos.x, viewport->Pos.y, viewport->Size.x, viewport->Size.y);

    const ImGuizmo::OPERATION operation =
        m_gizmoOperation == 1 ? ImGuizmo::ROTATE
                              : (m_gizmoOperation == 2 ? ImGuizmo::SCALE : ImGuizmo::TRANSLATE);
    const ImGuizmo::MODE mode = m_gizmoLocal ? ImGuizmo::LOCAL : ImGuizmo::WORLD;

    ImGuizmo::Manipulate(&view.m[0][0], &projection.m[0][0], operation, mode, &world.m[0][0]);

    if (ImGuizmo::IsUsing()) {
        // ワールド行列の変更をローカルTransformへ戻す。
        Core::Mat4 local = world;
        if (const Engine::Entity* parent = m_scene.FindEntity(entity->parentId)) {
            local = Core::Mat4Multiply(world, Core::Mat4Inverse(m_scene.GetWorldMatrix(*parent)));
        }
        Core::Mat4DecomposeTRS(local, entity->transform.position, entity->transform.rotation,
                               entity->transform.scale);
    }
}

void EditorScene::DrawMenuBar() {
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            // Play中の編集・保存はStopで破棄されるため、ファイル操作を無効化する。
            ImGui::BeginDisabled(m_playing);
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
            ImGui::EndDisabled();
            ImGui::Separator();
            if (ImGui::MenuItem("Exit")) {
                m_engine->RequestExit();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("GameObject")) {
            ImGui::BeginDisabled(m_playing);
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
            ImGui::EndDisabled();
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
            ImGui::Separator();
            const auto toolButton = [this](const char* label, int operation) {
                const bool active = m_gizmoOperation == operation;
                if (active) {
                    ImGui::PushStyleColor(ImGuiCol_Button, {0.25f, 0.45f, 0.85f, 1.0f});
                }
                if (ImGui::Button(label)) {
                    m_gizmoOperation = operation;
                }
                if (active) {
                    ImGui::PopStyleColor();
                }
            };
            toolButton("Move (W)", 0);
            toolButton("Rotate (E)", 1);
            toolButton("Scale (R)", 2);
            ImGui::Checkbox("Local", &m_gizmoLocal);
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
    CopyUtf8Truncated(sceneNameBuffer, sizeof(sceneNameBuffer), m_scene.name);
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

    // アセットのドロップでエンティティを作成する（パネルの空き領域が受け付け範囲）。
    ImVec2 dropArea = ImGui::GetContentRegionAvail();
    dropArea.y = dropArea.y < 24.0f ? 24.0f : dropArea.y;
    ImGui::Dummy(dropArea);
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
            const std::string dropped(static_cast<const char*>(payload->Data),
                                      static_cast<std::size_t>(payload->DataSize - 1));
            ApplyAssetDrop(dropped, true);
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::End();
}

void EditorScene::DrawProjectPanel() {
    namespace fs = std::filesystem;
    ImGui::Begin("Project");

    const fs::path sceneDir(GetSceneDirectory());
    const fs::path assetsDir = sceneDir / L"assets";

    if (ImGui::Button("Import Asset...")) {
        const std::wstring path =
            ShowFileDialog(m_engine->GetWindow().GetHandle(), false, DialogKind::Asset, L"");
        if (!path.empty()) {
            ImportAssetFile(path);
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("assets/ under the scene folder");
    ImGui::Separator();

    if (!fs::exists(assetsDir)) {
        ImGui::TextDisabled("No assets folder yet. Import a texture or OBJ model.");
        ImGui::End();
        return;
    }

    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(assetsDir)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const std::string relative =
            WideToUtf8(fs::relative(entry.path(), sceneDir).generic_wstring());
        if (!IsTexturePath(relative) && !IsModelPath(relative)) {
            continue;
        }
        ImGui::PushID(relative.c_str());
        ImGui::Selectable(relative.c_str());
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            ApplyAssetDrop(relative, false);
        }
        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload("MUDX_ASSET", relative.c_str(), relative.size() + 1);
            ImGui::TextUnformatted(relative.c_str());
            ImGui::EndDragDropSource();
        }
        ImGui::PopID();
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
    CopyUtf8Truncated(nameBuffer, sizeof(nameBuffer), entity->name);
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
                                                  Engine::MeshType::Cylinder, Engine::MeshType::Sphere,
                                                  Engine::MeshType::Custom};
                for (Engine::MeshType type : types) {
                    if (ImGui::Selectable(MeshTypeName(type), entity->meshRenderer->mesh == type)) {
                        entity->meshRenderer->mesh = type;
                    }
                }
                ImGui::EndCombo();
            }
            if (entity->meshRenderer->mesh == Engine::MeshType::Custom) {
                const std::string modelLabel = entity->meshRenderer->modelPath.empty()
                                                   ? "(Drop .obj / Click to select)"
                                                   : entity->meshRenderer->modelPath;
                if (ImGui::Button(modelLabel.c_str())) {
                    const std::wstring path = ShowFileDialog(
                        m_engine->GetWindow().GetHandle(), false, DialogKind::Model, L"");
                    if (!path.empty()) {
                        const std::string relative = ImportAssetFile(path);
                        if (!relative.empty()) {
                            entity->meshRenderer->modelPath = relative;
                        }
                    }
                }
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                        const std::string dropped(static_cast<const char*>(payload->Data),
                                                  static_cast<std::size_t>(payload->DataSize - 1));
                        if (IsModelPath(dropped)) {
                            entity->meshRenderer->modelPath = dropped;
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                ImGui::SameLine();
                ImGui::TextUnformatted("Model");
            }
            ImGui::ColorEdit3("Color", &entity->meshRenderer->color.r);
            ImGui::Checkbox("Checker Texture", &entity->meshRenderer->checkerTexture);
            {
                const std::string textureLabel = entity->meshRenderer->texturePath.empty()
                                                     ? "(Drop texture / Click to select)"
                                                     : entity->meshRenderer->texturePath;
                if (ImGui::Button(textureLabel.c_str())) {
                    const std::wstring path = ShowFileDialog(
                        m_engine->GetWindow().GetHandle(), false, DialogKind::Texture, L"");
                    if (!path.empty()) {
                        const std::string relative = ImportAssetFile(path);
                        if (!relative.empty()) {
                            entity->meshRenderer->texturePath = relative;
                            entity->meshRenderer->checkerTexture = false;
                        }
                    }
                }
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                        const std::string dropped(static_cast<const char*>(payload->Data),
                                                  static_cast<std::size_t>(payload->DataSize - 1));
                        if (IsTexturePath(dropped)) {
                            entity->meshRenderer->texturePath = dropped;
                            entity->meshRenderer->checkerTexture = false;
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                ImGui::SameLine();
                ImGui::TextUnformatted("Texture");
                if (!entity->meshRenderer->texturePath.empty()) {
                    ImGui::SameLine();
                    if (ImGui::Button("Clear Texture")) {
                        entity->meshRenderer->texturePath.clear();
                    }
                }
            }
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
    // Play中は回転などで常に変化するため、未保存判定はしない。
    const bool dirty = !m_playing && m_scene.Serialize() != m_savedJson;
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
    if (!m_initialized) {
        return;
    }
    // 3Dシーンを先に描き、その上にエディタUIを重ねる。
    Core::Mat4 view;
    float fovY = kEditorFovY;
    if (m_playing && m_scene.GetMainCameraView(view, fovY)) {
        m_sceneRenderer.Render(m_scene, view, fovY, 0, false);
    } else {
        m_sceneRenderer.Render(m_scene, m_editorCamera.GetViewMatrix(), kEditorFovY,
                               m_playing ? 0 : m_selectedId, !m_playing);
    }

    // ImGuiフレームは FrameUpdate で開始済み。ここでは描画だけを行う。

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
    // Play中の編集はStopで破棄されるため、編集パネルを無効化する（Consoleは閲覧用に有効）。
    ImGui::BeginDisabled(m_playing);
    DrawHierarchyPanel();
    DrawInspectorPanel();
    DrawProjectPanel();
    ImGui::EndDisabled();
    DrawConsolePanel();
    DrawGizmo();
    DrawResultPopup();

    // Viewport操作の案内（中央下部）。
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::GetForegroundDrawList()->AddText(
        {viewport->Pos.x + 12.0f, viewport->Pos.y + viewport->Size.y - 24.0f},
        IM_COL32(200, 210, 225, 200),
        m_playing ? "Playing: main camera view. Press Stop to return to editing."
                  : "Viewport: Left-click = Select, W/E/R = Gizmo, Right-hold + WASD = Fly (Shift = Fast), Middle-drag = Pan, Wheel = Dolly");

    UpdateWindowTitle();

    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
}

} // namespace MuDX::Editor
