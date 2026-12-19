#include "EditorScene.h"

#include "../Engine/MeshLod.h"
#include "../Engine/TextureImporter.h"

#include "BuildAssetCollect.h"
#include "BuildAssetScan.h"
#include "EditorSettings.h"
#include "EditorTooltips.h"
#include "FogInspector.h"
#include "InspectorFields.h"
#include "IblInspector.h"
#include "PostProcessInspector.h"
#include "SkyInspector.h"
#include "UiInspector.h"
#include "ViewportMath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include "../Core/AssetPath.h"
#include "../Core/Log.h"
#include "../Core/ThumbnailMath.h"
#include "../Engine/Font.h"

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

// NDC座標（x,y: -1..1、z: 0..1）を逆ビュー投影行列でワールド座標へ戻す。
// Mat4TransformPoint は同次除算をしないため、w で割って求める。
Core::Vec3 UnprojectNdc(const Core::Mat4& inverseViewProjection, float ndcX, float ndcY,
                        float ndcZ) {
    const Core::Mat4& m = inverseViewProjection;
    const float x = ndcX * m.m[0][0] + ndcY * m.m[1][0] + ndcZ * m.m[2][0] + m.m[3][0];
    const float y = ndcX * m.m[0][1] + ndcY * m.m[1][1] + ndcZ * m.m[2][1] + m.m[3][1];
    const float z = ndcX * m.m[0][2] + ndcY * m.m[1][2] + ndcZ * m.m[2][2] + m.m[3][2];
    const float w = ndcX * m.m[0][3] + ndcY * m.m[1][3] + ndcZ * m.m[2][3] + m.m[3][3];
    const float invW = std::abs(w) > 1e-8f ? 1.0f / w : 0.0f;
    return {x * invW, y * invW, z * invW};
}

const char* MeshTypeName(Engine::MeshType type) {
    switch (type) {
    case Engine::MeshType::Cube: return "Cube";
    case Engine::MeshType::Plane: return "Plane";
    case Engine::MeshType::Cylinder: return "Cylinder";
    case Engine::MeshType::Sphere: return "Sphere";
    case Engine::MeshType::Custom: return "Custom (OBJ)";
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
    // ツールチップ説明文で使う文字を確実に描画できるよう、日本語範囲へ
    // 説明文の全文字を足した範囲を作る（範囲はフォントが使い続けるため
    // 静的領域に保持する）。
    static ImVector<ImWchar> glyphRanges;
    if (glyphRanges.empty()) {
        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(io.Fonts->GetGlyphRangesJapanese());
        for (const char* text : kAllTooltipTexts) {
            builder.AddText(text);
        }
        // 数値欄の末尾ヒントは一覧外のため、明示的に足す。
        builder.AddText(kNumericTipSuffix);
        // Undo履歴パネルのラベルと固定文言も描画できるよう足す。
        for (const char* text : kUndoLabelTexts) {
            builder.AddText(text);
        }
        for (const char* text : kUndoHistoryPanelTexts) {
            builder.AddText(text);
        }
        // 整列・等間隔配置のUndoラベルも描画できるよう足す。
        for (const char* text : kAlignLabelTexts) {
            builder.AddText(text);
        }
        // ヘルプウィンドウの文言も描画できるよう足す。
        for (const char* text : HelpAllTexts()) {
            builder.AddText(text);
        }
        builder.BuildRanges(&glyphRanges);
    }
    ImFontConfig config;
    config.Flags |= ImFontFlags_NoLoadError; // 見つからない候補でアサートさせない
    for (const char* path : candidates) {
        if (io.Fonts->AddFontFromFileTTF(path, 16.0f, &config, glyphRanges.Data)) {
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

// ショートカット設定ファイルのパス。ユーザーごとの設定として
// %LOCALAPPDATA%\MuDXEditor\shortcuts.json に置き、環境変数が取れない場合は
// 実行ファイルの隣にフォールバックする。環境変数は SDLCheck 対策で
// GetEnvironmentVariableW を使う（std::getenv は C4996 になる）。
std::filesystem::path GetShortcutsFilePath() {
    wchar_t buffer[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        return std::filesystem::path(buffer) / L"MuDXEditor" / L"shortcuts.json";
    }
    return std::filesystem::path(GetExeDirectory()) / L"shortcuts.json";
}

// エディタ設定ファイルのパス（ショートカット設定と同じフォルダ）。
std::filesystem::path GetEditorSettingsFilePath() {
    wchar_t buffer[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        return std::filesystem::path(buffer) / L"MuDXEditor" / L"editor_settings.json";
    }
    return std::filesystem::path(GetExeDirectory()) / L"editor_settings.json";
}

// 最近使った一覧の項目が指すファイルが存在するか（UTF-8パス）。
// 存在しない項目はメニューで無効化し、「Remove Missing Items」で除去できる。
bool RecentFileExistsUtf8(const std::string& pathUtf8) {
    std::error_code error;
    return std::filesystem::is_regular_file(
        std::filesystem::path(std::u8string(pathUtf8.begin(), pathUtf8.end())), error);
}

// Platform::Key を ImGuiKey へ変換する（マルチビューポート時の入力転送用）。
// 対応しないキーは ImGuiKey_None を返す。
ImGuiKey ToImGuiKey(Platform::Key key) {
    switch (key) {
    case Platform::Key::Left: return ImGuiKey_LeftArrow;
    case Platform::Key::Right: return ImGuiKey_RightArrow;
    case Platform::Key::Up: return ImGuiKey_UpArrow;
    case Platform::Key::Down: return ImGuiKey_DownArrow;
    case Platform::Key::W: return ImGuiKey_W;
    case Platform::Key::A: return ImGuiKey_A;
    case Platform::Key::S: return ImGuiKey_S;
    case Platform::Key::D: return ImGuiKey_D;
    case Platform::Key::Q: return ImGuiKey_Q;
    case Platform::Key::E: return ImGuiKey_E;
    case Platform::Key::R: return ImGuiKey_R;
    case Platform::Key::Space: return ImGuiKey_Space;
    case Platform::Key::Escape: return ImGuiKey_Escape;
    case Platform::Key::Enter: return ImGuiKey_Enter;
    case Platform::Key::Delete: return ImGuiKey_Delete;
    case Platform::Key::Num1: return ImGuiKey_1;
    case Platform::Key::Num2: return ImGuiKey_2;
    case Platform::Key::Num3: return ImGuiKey_3;
    case Platform::Key::F1: return ImGuiKey_F1;
    case Platform::Key::M: return ImGuiKey_M;
    case Platform::Key::Z: return ImGuiKey_Z;
    case Platform::Key::Y: return ImGuiKey_Y;
    case Platform::Key::LeftShift: return ImGuiKey_LeftShift;
    case Platform::Key::RightShift: return ImGuiKey_RightShift;
    case Platform::Key::LeftControl: return ImGuiKey_LeftCtrl;
    case Platform::Key::RightControl: return ImGuiKey_RightCtrl;
    case Platform::Key::LeftAlt: return ImGuiKey_LeftAlt;
    case Platform::Key::RightAlt: return ImGuiKey_RightAlt;
    }
    return ImGuiKey_None;
}

ImGuiMouseButton ToImGuiMouseButton(Platform::MouseButton button) {
    switch (button) {
    case Platform::MouseButton::Left: return ImGuiMouseButton_Left;
    case Platform::MouseButton::Right: return ImGuiMouseButton_Right;
    case Platform::MouseButton::Middle: return ImGuiMouseButton_Middle;
    }
    return ImGuiMouseButton_Left;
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
    Script,
    Asset,
    Folder,
    Project,
    Font,
    Audio,
    Motion,
    Prefab,
    Material,
};

std::wstring ShowFileDialog(HWND owner, bool saveDialog, DialogKind kind,
                            const std::wstring& defaultFileName,
                            const std::wstring& initialFolder = L"") {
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
            {L"3D Model (*.obj;*.fbx)", L"*.obj;*.fbx"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
    } else if (kind == DialogKind::Script) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"C# Script (*.cs)", L"*.cs"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
    } else if (kind == DialogKind::Project) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"MuDX Project (project.json)", L"project.json"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
    } else if (kind == DialogKind::Audio) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"Audio (*.wav;*.mp3;*.ogg)", L"*.wav;*.mp3;*.ogg"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
    } else if (kind == DialogKind::Font) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"Fonts (*.ttf;*.ttc;*.otf)", L"*.ttf;*.ttc;*.otf"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
    } else if (kind == DialogKind::Motion) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"Motion FBX (*.fbx)", L"*.fbx"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
    } else if (kind == DialogKind::Prefab) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"MuDX Prefab (*.prefab.json)", L"*.prefab.json"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
        dialog->SetDefaultExtension(L"prefab.json");
    } else if (kind == DialogKind::Material) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"MuDX Material (*.material.json)", L"*.material.json"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
        dialog->SetDefaultExtension(L"material.json");
    } else if (kind == DialogKind::Asset) {
        const COMDLG_FILTERSPEC filters[] = {
            {L"Assets (*.png;*.jpg;*.jpeg;*.bmp;*.obj;*.fbx;*.cs)",
             L"*.png;*.jpg;*.jpeg;*.bmp;*.obj;*.fbx;*.cs"},
            {L"All Files (*.*)", L"*.*"},
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
    }
    if (!defaultFileName.empty()) {
        dialog->SetFileName(defaultFileName.c_str());
    }
    if (!initialFolder.empty()) {
        // 初期フォルダを指定する（存在しない場合はダイアログ既定のまま）。
        Microsoft::WRL::ComPtr<IShellItem> folderItem;
        if (SUCCEEDED(SHCreateItemFromParsingName(initialFolder.c_str(), nullptr,
                                                  IID_PPV_ARGS(&folderItem)))) {
            dialog->SetFolder(folderItem.Get());
        }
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
    // 一時ファイルへ書いてから置き換える（書き込み途中で落ちても
    // 既存のシーンファイルや復旧ファイルが壊れないようにする）。
    return WriteFileAtomically(std::filesystem::path(path), text);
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

// 種類判定は AssetTree.h の ClassifyAssetPath に集約する。
bool IsTexturePath(const std::string& path) {
    return ClassifyAssetPath(path) == AssetKind::Texture;
}

bool IsModelPath(const std::string& path) {
    return ClassifyAssetPath(path) == AssetKind::Model;
}

bool IsScriptPath(const std::string& path) {
    return ClassifyAssetPath(path) == AssetKind::Script;
}

bool IsAudioPath(const std::string& path) {
    return ClassifyAssetPath(path) == AssetKind::Audio;
}

bool IsFontPath(const std::string& path) {
    return ClassifyAssetPath(path) == AssetKind::Font;
}

bool IsScenePath(const std::string& path) {
    return ClassifyAssetPath(path) == AssetKind::Scene;
}

bool IsPrefabPath(const std::string& path) {
    return ClassifyAssetPath(path) == AssetKind::Prefab;
}

bool IsMaterialPath(const std::string& path) {
    return ClassifyAssetPath(path) == AssetKind::Material;
}

// フルパスをプロジェクト基準の相対パス（UTF-8、'/'区切り）へ変換する。
// プロジェクト外（別ドライブを含む）の場合は false。判定はパス要素単位で
// 行うため、'..data' のような名前のフォルダを外扱いしない。
bool TryMakeProjectRelativePath(const std::filesystem::path& fullPath,
                                const std::filesystem::path& projectDir,
                                std::string& outRelative) {
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path relative = fs::relative(fullPath, projectDir, error);
    if (error || relative.empty() || relative.is_absolute()) {
        return false;
    }
    for (const fs::path& part : relative) {
        if (part == L"..") {
            return false; // プロジェクト外へ出る
        }
        break; // 先頭要素だけ見ればよい（relative は先頭にのみ '..' が並ぶ）
    }
    outRelative = WideToUtf8(relative.generic_wstring());
    return !outRelative.empty();
}

// 相対パスがプロジェクトフォルダ内を指すフルパスへ変換する。
// 絶対パスや '..' による脱出は拒否する（読み書き共通の入口）。
bool TryResolveProjectPath(const std::filesystem::path& projectDir,
                           const std::string& relativePath, std::filesystem::path& outFullPath,
                           std::string& outNormalized) {
    if (!NormalizeProjectRelativePath(relativePath, outNormalized)) {
        return false;
    }
    outFullPath = projectDir /
                  std::filesystem::path(std::u8string(outNormalized.begin(), outNormalized.end()));
    // 字句正規化で外へ出ないことを要素単位でも確認する（念のため）。
    std::string roundTrip;
    return TryMakeProjectRelativePath(outFullPath, projectDir, roundTrip);
}

// Projectパネルで種類ラベルに使う色。
ImVec4 AssetKindColor(AssetKind kind) {
    switch (kind) {
    case AssetKind::Model: return {0.55f, 0.80f, 1.00f, 1.0f};
    case AssetKind::Texture: return {0.65f, 1.00f, 0.65f, 1.0f};
    case AssetKind::Script: return {1.00f, 0.85f, 0.45f, 1.0f};
    case AssetKind::Audio: return {1.00f, 0.60f, 0.85f, 1.0f};
    case AssetKind::Font: return {0.80f, 0.70f, 1.00f, 1.0f};
    case AssetKind::Prefab: return {0.45f, 0.95f, 0.85f, 1.0f};
    case AssetKind::Material: return {0.95f, 0.55f, 0.95f, 1.0f};
    case AssetKind::Scene: return {1.00f, 0.70f, 0.40f, 1.0f};
    case AssetKind::Other: return {0.70f, 0.70f, 0.70f, 1.0f};
    }
    return {0.70f, 0.70f, 0.70f, 1.0f};
}

// サムネイルを生成する種類か（画像・モデル・フォント・モデルを持つプレハブ）。
bool AssetHasThumbnail(AssetKind kind) {
    return kind == AssetKind::Model || kind == AssetKind::Texture || kind == AssetKind::Font ||
           kind == AssetKind::Prefab;
}

// ファイルの更新情報（サムネイルの鮮度判定用）を取得する。
ThumbnailFileStamp MakeThumbnailFileStamp(const std::filesystem::directory_entry& entry) {
    std::error_code error;
    const std::filesystem::file_time_type writeTime = entry.last_write_time(error);
    if (error) {
        return {};
    }
    const std::uintmax_t fileSize = entry.file_size(error);
    if (error) {
        return {};
    }
    ThumbnailFileStamp stamp;
    stamp.writeTimeTicks = static_cast<std::int64_t>(writeTime.time_since_epoch().count());
    stamp.fileSize = static_cast<std::uint64_t>(fileSize);
    stamp.valid = true;
    return stamp;
}

// 表示幅に収まるよう文字列を省略する（UTF-8の文字境界で切る）。
std::string TruncateTextToWidth(const std::string& text, float maxWidth) {
    if (ImGui::CalcTextSize(text.c_str()).x <= maxWidth) {
        return text;
    }
    const std::string ellipsis = "...";
    std::string result;
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 1;
        if (lead >= 0xF0) {
            length = 4;
        } else if (lead >= 0xE0) {
            length = 3;
        } else if (lead >= 0xC0) {
            length = 2;
        }
        if (i + length > text.size()) {
            break;
        }
        const std::string candidate = result + text.substr(i, length);
        if (ImGui::CalcTextSize((candidate + ellipsis).c_str()).x > maxWidth) {
            break;
        }
        result = candidate;
        i += length;
    }
    return result + ellipsis;
}

// 透明部分が分かるよう市松模様を描く。
void DrawCheckerboard(ImDrawList* drawList, ImVec2 minPos, ImVec2 maxPos) {
    constexpr float kCell = 10.0f;
    const ImU32 light = IM_COL32(74, 77, 86, 255);
    const ImU32 dark = IM_COL32(52, 55, 63, 255);
    int row = 0;
    for (float y = minPos.y; y < maxPos.y; y += kCell, ++row) {
        int column = 0;
        for (float x = minPos.x; x < maxPos.x; x += kCell, ++column) {
            const ImVec2 cellMax{std::min(x + kCell, maxPos.x), std::min(y + kCell, maxPos.y)};
            drawList->AddRectFilled({x, y}, cellMax, ((row + column) % 2 == 0) ? light : dark);
        }
    }
}

// サムネイル画像を正方形の枠へ縦横比を保って描く。
void DrawThumbnailImage(ImDrawList* drawList, ID3D11ShaderResourceView* view,
                        std::uint32_t sourceWidth, std::uint32_t sourceHeight, ImVec2 boxMin,
                        float boxSize, bool hasAlpha) {
    const ImVec2 boxMax{boxMin.x + boxSize, boxMin.y + boxSize};
    drawList->AddRectFilled(boxMin, boxMax, IM_COL32(24, 26, 32, 255), 3.0f);
    if (hasAlpha) {
        DrawCheckerboard(drawList, boxMin, boxMax);
    }
    if (view != nullptr && sourceWidth > 0 && sourceHeight > 0) {
        const Core::ThumbnailFitRect fit = Core::FitThumbnailRect(
            static_cast<float>(sourceWidth), static_cast<float>(sourceHeight), boxSize, boxSize);
        const ImVec2 imageMin{boxMin.x + fit.offsetX, boxMin.y + fit.offsetY};
        const ImVec2 imageMax{imageMin.x + fit.width, imageMin.y + fit.height};
        drawList->AddImage(reinterpret_cast<ImTextureID>(view), imageMin, imageMax);
    }
    drawList->AddRect(boxMin, boxMax, IM_COL32(90, 95, 110, 255), 3.0f);
}

// サムネイルが無い種類・生成待ちのときに種類ラベルを枠へ描く。
void DrawKindBadge(ImDrawList* drawList, AssetKind kind, ImVec2 boxMin, float boxSize,
                   bool pending) {
    const ImVec2 boxMax{boxMin.x + boxSize, boxMin.y + boxSize};
    drawList->AddRectFilled(boxMin, boxMax, IM_COL32(24, 26, 32, 255), 3.0f);
    const char* label = AssetKindLabel(kind);
    const ImVec2 textSize = ImGui::CalcTextSize(label);
    const ImVec2 textPos{boxMin.x + (boxSize - textSize.x) * 0.5f,
                         boxMin.y + (boxSize - textSize.y) * 0.5f -
                             (pending ? textSize.y * 0.5f : 0.0f)};
    drawList->AddText(textPos, ImGui::GetColorU32(AssetKindColor(kind)), label);
    if (pending) {
        const char* dots = "...";
        const ImVec2 dotsSize = ImGui::CalcTextSize(dots);
        drawList->AddText({boxMin.x + (boxSize - dotsSize.x) * 0.5f,
                           textPos.y + textSize.y},
                          IM_COL32(160, 165, 180, 255), dots);
    }
    drawList->AddRect(boxMin, boxMax, IM_COL32(90, 95, 110, 255), 3.0f);
}

// フォルダアイコンを正方形の枠へ描く（外部画像は使わず描画リストで描く）。
void DrawFolderIcon(ImDrawList* drawList, ImVec2 boxMin, float boxSize) {
    const ImVec2 boxMax{boxMin.x + boxSize, boxMin.y + boxSize};
    drawList->AddRectFilled(boxMin, boxMax, IM_COL32(24, 26, 32, 255), 3.0f);

    const float width = boxSize * 0.84f;
    const float height = boxSize * 0.60f;
    const float x = boxMin.x + (boxSize - width) * 0.5f;
    const float y = boxMin.y + boxSize * 0.24f;
    const ImU32 backColor = IM_COL32(196, 144, 52, 255);
    const ImU32 frontColor = IM_COL32(232, 178, 84, 255);
    const ImU32 outlineColor = IM_COL32(120, 86, 30, 255);
    // 背面のタブ（左上の出っ張り）。
    drawList->AddRectFilled({x, y - height * 0.16f}, {x + width * 0.44f, y + height * 0.12f},
                            backColor, 3.0f);
    // 前面の本体。
    drawList->AddRectFilled({x, y}, {x + width, y + height}, frontColor, 4.0f);
    drawList->AddRect({x, y}, {x + width, y + height}, outlineColor, 4.0f);
    // 前面の上部に薄い線を入れて、開口部らしく見せる。
    drawList->AddLine({x + 3.0f, y + height * 0.22f}, {x + width - 3.0f, y + height * 0.22f},
                      outlineColor, 1.0f);
    drawList->AddRect(boxMin, boxMax, IM_COL32(90, 95, 110, 255), 3.0f);
}

} // namespace

EditorScene::~EditorScene() {
    if (m_initialized) {
        // 正常終了時、未保存変更がなければ復旧ファイルを残さない。
        // 未保存変更がある場合は、現在の編集状態を復旧ファイルへ書き出してから
        // 終わる（自動保存の間隔に達していない編集も、ウィンドウを閉じた
        // 場合に失わないため。次回起動時に復旧を提案する）。
        // Play中は Play開始時点のスナップショットで未保存判定し、その内容を書く。
        const bool unsaved = m_playing ? (m_playSnapshot != m_savedJson) : IsSceneDirty();
        if (unsaved) {
            WriteAutosaveJson(m_playing ? m_playSnapshot : m_scene.Serialize());
        } else {
            DeleteCurrentSceneAutosave();
        }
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
    // Scene/Game表示用レンダーターゲット（パネルサイズに合わせて後で作り直す）。
    engine.GetGraphics().CreateRenderTarget(m_viewportTarget, 1280, 720);
    engine.GetGraphics().CreateRenderTarget(m_gameTarget, 1280, 720);
    m_scene.CreateDefaultScene();
    m_savedJson = m_scene.Serialize();
    ResetUndoHistory();
    RefreshAssetBaseDirectory();
    m_editorCamera.SetPosition({6.0f, 5.0f, -8.0f});
    m_editorCamera.SetYawPitch(-0.64f, -0.46f);

    // マルチビューポートの有効/無効はImGui初期化時に決まるため、
    // コンテキスト作成前にエディタ設定を読み込む。
    LoadEditorSettings();
    m_multiViewportEnabled = m_multiViewportSetting;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    if (m_multiViewportEnabled) {
        io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
    }
    LoadEditorFont(io);
    ImGui::StyleColorsDark();
    if (m_multiViewportEnabled) {
        // プラットフォームウィンドウでは角丸と半透明背景が不自然になるため、
        // ImGuiの推奨どおり角丸なし・不透明背景にする。
        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowRounding = 0.0f;
        style.Colors[ImGuiCol_WindowBg].w = 1.0f;
    }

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
    // キー名の解決にImGuiコンテキストが要るため、初期化の最後に読み込む。
    LoadShortcuts();
    RefreshCameraBookmarkScene();
    return true;
}

void EditorScene::LoadEditorSettings() {
    const std::filesystem::path path = GetEditorSettingsFilePath();
    std::ifstream file(path);
    if (!file) {
        return; // 設定ファイルが無ければ既定値（マルチビューポート有効）のまま
    }
    const std::string text{std::istreambuf_iterator<char>(file),
                           std::istreambuf_iterator<char>()};
    EditorSettings settings;
    if (!ParseEditorSettings(text, settings)) {
        // 壊れた設定では既定値で起動する（エディタ自体は止めない）。
        Core::LogWarning("Editor: editor settings file is invalid, using defaults");
        return;
    }
    m_multiViewportSetting = settings.multiViewport;
    m_recentItems = settings.recentItems;
}

void EditorScene::SaveEditorSettings() {
    const std::filesystem::path path = GetEditorSettingsFilePath();
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    EditorSettings settings;
    settings.multiViewport = m_multiViewportSetting;
    settings.recentItems = m_recentItems;
    // 書き込み途中で落ちても既存設定が壊れないよう原子的に書き出す。
    if (!WriteFileAtomically(path, SerializeEditorSettings(settings))) {
        Core::LogWarning("Editor: could not save editor settings file");
    }
}

bool EditorScene::IsMainWindowForeground() const {
    return m_engine && GetForegroundWindow() == m_engine->GetWindow().GetHandle();
}

Core::Vec2 EditorScene::GetEditorMousePosition() const {
    if (m_multiViewportEnabled) {
        // マルチビューポート時はImGui座標（画面座標）で統一する。
        // Viewport矩形もGetCursorScreenPos由来の同じ座標系になる。
        const ImVec2 mouse = ImGui::GetMousePos();
        return {mouse.x, mouse.y};
    }
    return m_engine->GetInput().GetMousePosition();
}

Core::Vec2 EditorScene::GetEditorMouseDelta() const {
    // メインウィンドウにフォーカスがある間はRaw Input由来の移動量を使う
    // （ポインタ加速の影響を受けないため）。プラットフォームウィンドウ側では
    // メインへ移動量が届かないためImGui側の移動量を使う。
    if (m_multiViewportEnabled && !IsMainWindowForeground()) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        return {delta.x, delta.y};
    }
    return m_engine->GetInput().GetMouseDelta();
}

float EditorScene::GetEditorMouseWheel() const {
    if (m_multiViewportEnabled && !IsMainWindowForeground()) {
        return ImGui::GetIO().MouseWheel;
    }
    return m_engine->GetInput().GetMouseWheelDelta();
}

bool EditorScene::IsEditorMouseDown(Platform::MouseButton button) const {
    if (m_engine->GetInput().IsMouseButtonDown(button)) {
        return true;
    }
    return m_multiViewportEnabled && ImGui::IsMouseDown(ToImGuiMouseButton(button));
}

bool EditorScene::IsEditorMousePressed(Platform::MouseButton button) const {
    if (m_engine->GetInput().IsMouseButtonPressed(button)) {
        return true;
    }
    return m_multiViewportEnabled && ImGui::IsMouseClicked(ToImGuiMouseButton(button));
}

bool EditorScene::IsEditorMouseReleased(Platform::MouseButton button) const {
    if (m_engine->GetInput().IsMouseButtonReleased(button)) {
        return true;
    }
    return m_multiViewportEnabled && ImGui::IsMouseReleased(ToImGuiMouseButton(button));
}

bool EditorScene::IsEditorMousePhysicallyDown(Platform::MouseButton button) const {
    if (m_engine->GetInput().IsMouseButtonPhysicallyDown(button)) {
        return true;
    }
    return m_multiViewportEnabled && ImGui::IsMouseDown(ToImGuiMouseButton(button));
}

void EditorScene::UpdateScreenUiPlay() {
    Platform::Input& input = m_engine->GetInput();
    // 画面固定UIの判定はGameパネルの画像矩形で行う（Sceneビュー上の
    // クリックでUIボタンが反応しないようにする）。メインカメラが無く
    // 映像が出ていない間は、見えないボタンを押せないよう判定しない。
    if (!m_gameViewVisible || m_gameWidth <= 0.0f || m_gameHeight <= 0.0f ||
        m_scene.FindMainCamera() == nullptr) {
        m_screenUi.Reset();
        input.SetUiMouseConsumed(false);
        return;
    }
    const Core::Vec2 mouse = GetEditorMousePosition();
    const float mouseX = mouse.x - m_gamePosX;
    const float mouseY = mouse.y - m_gamePosY;
    const bool mouseInside = m_gameHovered && IsMouseInGameView();
    m_screenUi.Update(m_scene, m_gameWidth, m_gameHeight, mouseX, mouseY, mouseInside,
                      IsEditorMousePhysicallyDown(Platform::MouseButton::Left),
                      IsEditorMousePressed(Platform::MouseButton::Left),
                      IsEditorMouseReleased(Platform::MouseButton::Left));
    // ボタン押下が始まったフレームは、蓄積済みのステップ入力も捨てる
    // （押下前の移動量やボタン状態がゲーム側へ漏れないように）。
    if (m_screenUi.PressStartedThisFrame()) {
        input.SuppressMouseUntilRelease();
    }
    input.SetUiMouseConsumed(m_screenUi.ConsumedMouse());
    // クリックはフレーム単位で通知する（シーン遷移はステップ側で処理される）。
    m_scriptSystem.DispatchUiClicks(m_scene, m_screenUi.ConsumeClicks());
}

bool EditorScene::HandleUiElementPickingAndDrag() {
    if (m_viewportWidth <= 0.0f || m_viewportHeight <= 0.0f) {
        m_uiDragActive = false;
        return false;
    }
    const Core::Vec2 mouse = GetEditorMousePosition();
    const float mouseX = mouse.x - m_viewportPosX;
    const float mouseY = mouse.y - m_viewportPosY;
    const bool leftDown = IsEditorMousePhysicallyDown(Platform::MouseButton::Left);

    if (m_uiDragActive) {
        Engine::Entity* dragged = m_scene.FindEntity(m_uiDragEntityId);
        if (!dragged || !dragged->uiElement || !leftDown) {
            m_uiDragActive = false;
            m_uiDragEntityId = 0;
            return dragged != nullptr;
        }
        const float scale = Engine::ComputeUiScale(m_viewportWidth, m_viewportHeight,
                                                   m_scene.uiReferenceWidth,
                                                   m_scene.uiReferenceHeight);
        if (scale > 0.0f) {
            dragged->uiElement->offset = {
                m_uiDragStartOffset.x + (mouseX - m_uiDragStartMouseX) / scale,
                m_uiDragStartOffset.y + (mouseY - m_uiDragStartMouseY) / scale};
        }
        return true;
    }

    if (!m_viewportHovered || !IsMouseInViewport() || ImGuizmo::IsOver() ||
        ImGuizmo::IsUsing() || IsMouseOverAxisGizmo() ||
        !IsEditorMousePressed(Platform::MouseButton::Left)) {
        return false;
    }
    const std::uint32_t hitId = Engine::HitTestUiElement(m_scene, m_viewportWidth,
                                                         m_viewportHeight, mouseX, mouseY);
    if (hitId == 0) {
        return false;
    }
    // UI要素を掴んだら選択してドラッグを開始する（3Dピッキングは行わない）。
    // 既に選択済みの場合は選択を維持し、そのままドラッグできるようにする。
    if (!IsSelected(hitId)) {
        SetSingleSelection(hitId);
        m_selectionAnchorId = hitId;
    }
    if (Engine::Entity* hit = m_scene.FindEntity(hitId); hit && hit->uiElement) {
        m_uiDragActive = true;
        m_uiDragEntityId = hitId;
        m_uiDragStartMouseX = mouseX;
        m_uiDragStartMouseY = mouseY;
        m_uiDragStartOffset = hit->uiElement->offset;
    }
    return true;
}

bool EditorScene::IsEditorKeyDown(Platform::Key key) const {
    if (m_engine->GetInput().IsKeyDown(key)) {
        return true;
    }
    if (!m_multiViewportEnabled) {
        return false;
    }
    const ImGuiKey imguiKey = ToImGuiKey(key);
    return imguiKey != ImGuiKey_None && ImGui::IsKeyDown(imguiKey);
}

void EditorScene::UpdateGameInputRouting() {
    Platform::Input& input = m_engine->GetInput();
    const bool anyButtonHeld =
        IsEditorMousePhysicallyDown(Platform::MouseButton::Left) ||
        IsEditorMousePhysicallyDown(Platform::MouseButton::Right) ||
        IsEditorMousePhysicallyDown(Platform::MouseButton::Middle);
    const bool pressedThisFrame =
        IsEditorMousePressed(Platform::MouseButton::Left) ||
        IsEditorMousePressed(Platform::MouseButton::Right) ||
        IsEditorMousePressed(Platform::MouseButton::Middle);
    // Scene側で始まったドラッグ（ギズモ・カメラ操作・選択ドラッグ）は、
    // マウスがGameパネルへ越境しても全ボタン離上までScene側の操作として
    // 扱う（押したままのボタンや移動量がゲームへ漏れるのを防ぐ）。
    const bool sceneHoveredNow = m_viewportHovered && IsMouseInViewport();
    if (sceneHoveredNow && pressedThisFrame) {
        m_sceneDragActive = true;
    }
    if (!anyButtonHeld) {
        m_sceneDragActive = false;
    }
    GameInputRoutingInput routing;
    routing.playing = m_playing;
    routing.gameViewVisible = m_gameViewVisible;
    routing.gameHovered = m_gameHovered && IsMouseInGameView();
    routing.gameFocused = m_gameFocused;
    // ギズモ使用中もScene側操作として扱う（ボタン押下中のみ。パネル非表示で
    // 状態が残っても入力が止まり続けないようにする）。
    routing.sceneHovered =
        sceneHoveredNow || m_sceneDragActive || (ImGuizmo::IsUsing() && anyButtonHeld);
    routing.wantTextInput = ImGui::GetIO().WantTextInput;
    routing.dragCaptured = m_gameDragCaptured;
    routing.anyMouseButtonHeld = anyButtonHeld;
    const bool active = ComputeGameInputActive(routing);
    m_gameDragCaptured =
        UpdateGameDragCapture(m_gameDragCaptured, active, pressedThisFrame, anyButtonHeld);
    input.SetGameInputEnabled(active);
}

void EditorScene::ForwardPlatformGameInput() {
    // Play中、Gameパネルがプラットフォームウィンドウ内にあり、そちらへ
    // フォーカスがあるときだけ転送する。外部パネル（Inspector等）の操作は
    // Gameフォーカスが無いためゲームへ漏れない。
    const bool mainForeground = IsMainWindowForeground();
    const ImGuiIO& io = ImGui::GetIO();
    const bool active = m_playing && m_multiViewportEnabled && m_gameFocused &&
                        !mainForeground && !io.WantTextInput;
    if (!active) {
        // 転送が止まったら注入した押下状態を解放する（Inspectorへ移った後も
        // ゲーム側でキーが入りっぱなしになるのを防ぐ）。
        if (m_platformInputForwarded) {
            m_engine->GetInput().ReleaseInjectedState();
            m_platformInputForwarded = false;
            m_forwardedMouseDown[0] = m_forwardedMouseDown[1] = m_forwardedMouseDown[2] =
                false;
        }
        m_platformWasMainForeground = mainForeground;
        return;
    }
    Platform::Input& input = m_engine->GetInput();
    const Platform::Key keys[] = {
        Platform::Key::Left,  Platform::Key::Right, Platform::Key::Up,
        Platform::Key::Down,  Platform::Key::W,     Platform::Key::A,
        Platform::Key::S,     Platform::Key::D,     Platform::Key::Q,
        Platform::Key::E,     Platform::Key::R,     Platform::Key::Space,
        Platform::Key::Escape, Platform::Key::Enter, Platform::Key::Delete,
        Platform::Key::Num1,  Platform::Key::Num2,  Platform::Key::Num3,
        Platform::Key::F1,    Platform::Key::M,     Platform::Key::Z,
        Platform::Key::Y,     Platform::Key::LeftShift, Platform::Key::RightShift,
        Platform::Key::LeftControl, Platform::Key::RightControl,
        Platform::Key::LeftAlt, Platform::Key::RightAlt,
    };
    for (const Platform::Key key : keys) {
        const ImGuiKey imguiKey = ToImGuiKey(key);
        if (imguiKey != ImGuiKey_None) {
            input.InjectKeyState(key, ImGui::IsKeyDown(imguiKey));
        }
    }
    // マウスはGame画像上にあるときだけ転送する（別モニタへ動かした
    // 移動量でカメラが回らないように）。ただしボタンを押したまま
    // Game画像外へドラッグした場合は、離上まで転送を続ける
    // （メインウィンドウのマウスキャプチャと同じ扱い）。
    const bool anyForwardedMouseDown =
        m_forwardedMouseDown[0] || m_forwardedMouseDown[1] || m_forwardedMouseDown[2];
    if ((m_gameHovered && IsMouseInGameView()) || anyForwardedMouseDown) {
        const bool leftDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool rightDown = ImGui::IsMouseDown(ImGuiMouseButton_Right);
        const bool middleDown = ImGui::IsMouseDown(ImGuiMouseButton_Middle);
        input.InjectMouseButtonState(Platform::MouseButton::Left, leftDown);
        input.InjectMouseButtonState(Platform::MouseButton::Right, rightDown);
        input.InjectMouseButtonState(Platform::MouseButton::Middle, middleDown);
        m_forwardedMouseDown[0] = leftDown;
        m_forwardedMouseDown[1] = rightDown;
        m_forwardedMouseDown[2] = middleDown;
        // メインからフォーカスが移った直後のフレームは、メイン側で
        // 確定済みの移動量と重なるため移動量を転送しない（二重計上防止）。
        if (!m_platformWasMainForeground) {
            input.InjectMouseDelta({io.MouseDelta.x, io.MouseDelta.y});
        }
    }
    m_platformInputForwarded = true;
    m_platformWasMainForeground = mainForeground;
    // 一時停止中はステップ用エッジと移動量を捨てる。注入はエンジンの
    // 破棄判定より後に行われるため、ここで捨てないと再開時に漏れる。
    // フレーム単位のエッジ（ピッキング用）と押下状態は残す。
    if (m_paused) {
        input.ConsumeStepEdges();
    }
}

void EditorScene::LoadShortcuts() {
    const std::filesystem::path path = GetShortcutsFilePath();
    std::ifstream file(path);
    if (!file) {
        return; // 設定ファイルが無ければ既定割り当てのまま
    }
    const std::string text{std::istreambuf_iterator<char>(file),
                           std::istreambuf_iterator<char>()};
    if (!m_shortcuts.DeserializeFromJson(text)) {
        // 壊れた設定では既定値で起動する（エディタ自体は止めない）。
        Core::LogWarning("Editor: shortcuts file is invalid, using default bindings");
        return;
    }
    Core::LogInfo("Editor: shortcuts loaded");
}

void EditorScene::SaveShortcuts() {
    const std::filesystem::path path = GetShortcutsFilePath();
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream file(path);
    if (!file) {
        Core::LogWarning("Editor: could not save shortcuts file");
        return;
    }
    file << m_shortcuts.SerializeToJson();
}

bool EditorScene::ShortcutPressed(const char* commandId) {
    // 割り当てのキー入力待ち中と文字入力中は、通常ショートカットを発火させない。
    const ImGuiIO& io = ImGui::GetIO();
    if (m_shortcutWindowState.capture.IsActive() || io.WantTextInput) {
        return false;
    }
    const ShortcutBinding& binding = m_shortcuts.GetBinding(commandId);
    if (!binding.IsAssigned() || !ImGui::IsKeyPressed(binding.key, false)) {
        return false;
    }
    // 文脈で絞り、競合時は表の順で優先する（ShortcutManager の規則）。
    const ShortcutCommand* winner = m_shortcuts.ResolveWinner(
        binding.key, io.KeyCtrl, io.KeyShift, io.KeyAlt,
        m_playing ? ShortcutMode::Play : ShortcutMode::Edit);
    return winner && std::strcmp(winner->id, commandId) == 0;
}

void EditorScene::EnsureViewportRenderTarget() {
    const RenderTargetSize size = ComputeRenderTargetSize(m_viewportWidth, m_viewportHeight);
    if (!size.valid) {
        return;
    }
    // MSAA倍率が変わった場合も作り直す（設定変更を即座に反映する）。
    if (m_viewportTarget.width != size.width || m_viewportTarget.height != size.height ||
        m_viewportTarget.sampleCount != m_engine->GetGraphics().GetMsaaSamples()) {
        m_engine->GetGraphics().CreateRenderTarget(m_viewportTarget, size.width, size.height);
    }
}

void EditorScene::EnsureGameRenderTarget() {
    const RenderTargetSize size = ComputeRenderTargetSize(m_gameWidth, m_gameHeight);
    if (!size.valid) {
        return;
    }
    // MSAA倍率が変わった場合も作り直す（設定変更を即座に反映する）。
    if (m_gameTarget.width != size.width || m_gameTarget.height != size.height ||
        m_gameTarget.sampleCount != m_engine->GetGraphics().GetMsaaSamples()) {
        m_engine->GetGraphics().CreateRenderTarget(m_gameTarget, size.width, size.height);
    }
}

Core::Mat4 EditorScene::GetEditorView() const {
    if (m_viewport2D) {
        // XY平面を正面から見る（カメラは-Z側）。
        return Core::Mat4LookAtLH({m_camera2DCenter.x, m_camera2DCenter.y, -10.0f},
                                  {m_camera2DCenter.x, m_camera2DCenter.y, 0.0f},
                                  {0.0f, 1.0f, 0.0f});
    }
    return m_editorCamera.GetViewMatrix();
}

Core::Mat4 EditorScene::GetEditorProjection(float aspect) const {
    if (m_viewport2D) {
        return Core::Mat4OrthographicLH(m_orthoHalfHeight * 2.0f * aspect,
                                        m_orthoHalfHeight * 2.0f, 0.1f, 100.0f);
    }
    if (m_editorOrtho) {
        // 軸方向ビューの平行投影。近平面を負にして、カメラより手前の
        // ジオメトリも欠けないようにする（平行投影では奥行きが線形なため問題ない）。
        // 奥行き範囲は注視点距離に合わせて広げる（遠い注視点でも欠けないように）。
        const float range = std::max(1000.0f, m_viewDistance * 2.0f);
        return Core::Mat4OrthographicLH(m_ortho3DHalfHeight * 2.0f * aspect,
                                        m_ortho3DHalfHeight * 2.0f, -range, range);
    }
    // 遠平面は注視点距離に合わせて広げる（フォーカスで遠くへ寄った対象が
    // 遠平面で欠けないようにする）。
    const float farZ = std::clamp(m_viewDistance * 4.0f, 200.0f, 10000.0f);
    return Core::Mat4PerspectiveFovLH(kEditorFovY, aspect, 0.1f, farZ);
}

void EditorScene::GetViewportViewProjection(float aspect, Core::Mat4& outView,
                                            Core::Mat4& outProjection,
                                            bool& outOrthographic) const {
    // SceneビューはPlay中もエディタカメラで描く（ゲーム映像はGameパネル）。
    outView = GetEditorView();
    outProjection = GetEditorProjection(aspect);
    outOrthographic = m_viewport2D || m_editorOrtho;
}

bool EditorScene::GetGameViewProjection(float aspect, Core::Mat4& outView,
                                        Core::Mat4& outProjection) const {
    return m_scene.GetMainCameraProjection(aspect, outView, outProjection);
}

bool EditorScene::IsMouseInViewport() const {
    const Core::Vec2 mouse = GetEditorMousePosition();
    const ViewportRect rect{m_viewportPosX, m_viewportPosY, m_viewportWidth, m_viewportHeight};
    return IsPointInViewportRect(mouse.x, mouse.y, rect);
}

bool EditorScene::IsMouseInGameView() const {
    const Core::Vec2 mouse = GetEditorMousePosition();
    const ViewportRect rect{m_gamePosX, m_gamePosY, m_gameWidth, m_gameHeight};
    return IsPointInViewportRect(mouse.x, mouse.y, rect);
}

void EditorScene::UpdateEditorCamera(float deltaTime) {
    // Sceneパネルのホバー状態と矩形は前フレームの描画結果を使う
    // （パネル配置は急には変わらないため実用上問題ない）。
    // キー・マウスの状態そのものは Platform::Input の今フレーム分を使う。
    ImGuiIO& io = ImGui::GetIO();
    const bool viewportHovered = m_viewportHovered && IsMouseInViewport();
    const bool rightHeld = IsEditorMouseDown(Platform::MouseButton::Right);
    const bool middleHeld = IsEditorMouseDown(Platform::MouseButton::Middle);
    const Core::Vec2 mouseDelta = GetEditorMouseDelta();

    // ギズモのモード切替（割り当て表経由、既定はW/E/R）。
    // 右ボタン飛行中とウィジェットのキーボード使用中は除く（従来どおり）。
    if (viewportHovered && !rightHeld && !io.WantCaptureKeyboard) {
        if (ShortcutPressed("gizmo_move")) m_gizmoOperation = 0;
        if (ShortcutPressed("gizmo_rotate")) m_gizmoOperation = 1;
        if (ShortcutPressed("gizmo_scale")) m_gizmoOperation = 2;
    }

    // 2D表示: ドラッグでパン、ホイールでズーム、右ボタン+WASDでもパンする。
    if (m_viewport2D) {
        const float worldPerPixel =
            m_viewportHeight > 0.0f ? (m_orthoHalfHeight * 2.0f) / m_viewportHeight : 0.01f;
        if (viewportHovered && (rightHeld || middleHeld)) {
            m_camera2DCenter.x -= mouseDelta.x * worldPerPixel;
            m_camera2DCenter.y += mouseDelta.y * worldPerPixel;
        }
        if (viewportHovered && rightHeld) {
            const bool fast = IsEditorKeyDown(Platform::Key::LeftShift) ||
                              IsEditorKeyDown(Platform::Key::RightShift);
            const float speed = m_orthoHalfHeight * (fast ? 4.5f : 1.5f);
            Core::Vec2 move{};
            if (IsEditorKeyDown(Platform::Key::W)) move.y += 1.0f;
            if (IsEditorKeyDown(Platform::Key::S)) move.y -= 1.0f;
            if (IsEditorKeyDown(Platform::Key::D)) move.x += 1.0f;
            if (IsEditorKeyDown(Platform::Key::A)) move.x -= 1.0f;
            const float length = move.Length();
            if (length > 0.0f) {
                m_camera2DCenter = m_camera2DCenter + move * (speed * deltaTime / length);
            }
        }
        const float wheel = GetEditorMouseWheel();
        if (viewportHovered && !ImGuizmo::IsUsing() && wheel != 0.0f) {
            m_orthoHalfHeight =
                std::clamp(m_orthoHalfHeight * std::pow(0.9f, wheel), 0.5f, 100.0f);
        }
        return;
    }

    // Unity風: 右マウスを押している間だけ視点回転とWASD/QE移動が効く。
    // 移動量は実フレーム時間で進めるため、描画速度によらず滑らかに動く。
    // 平行投影中は回転を注視点まわりのオービットにし、WASDは画面平面の
    // 移動にする（前方移動は平行投影では見た目が変わらないため）。
    // 投影自体はオービットしても平行のまま保たれる（中心クリックや
    // Persp/Orthoボタンで透視へ戻す）。
    if (viewportHovered && rightHeld) {
        const bool rotated = mouseDelta.x != 0.0f || mouseDelta.y != 0.0f;
        if (m_editorOrtho) {
            // 注視点（前方 m_viewDistance の点）を中心に回る。
            const Core::Vec3 pivot =
                m_editorCamera.GetPosition() + m_editorCamera.GetForward() * m_viewDistance;
            m_editorCamera.Rotate(mouseDelta.x * 0.005f, -mouseDelta.y * 0.005f);
            m_editorCamera.SetPosition(pivot - m_editorCamera.GetForward() * m_viewDistance);
        } else {
            m_editorCamera.Rotate(mouseDelta.x * 0.005f, -mouseDelta.y * 0.005f);
        }
        if (rotated) {
            m_currentAxisView = AxisView::None; // 手動回転で軸方向から外れる
        }

        const bool fast = IsEditorKeyDown(Platform::Key::LeftShift) ||
                          IsEditorKeyDown(Platform::Key::RightShift);
        const Core::Vec3 forward = m_editorCamera.GetForward();
        const Core::Vec3 right = m_editorCamera.GetRight();
        Core::Vec3 move{};
        if (m_editorOrtho) {
            const Core::Vec3 up = m_editorCamera.GetUpVector();
            if (IsEditorKeyDown(Platform::Key::W)) move = move + up;
            if (IsEditorKeyDown(Platform::Key::S)) move = move - up;
            if (IsEditorKeyDown(Platform::Key::D)) move = move + right;
            if (IsEditorKeyDown(Platform::Key::A)) move = move - right;
            if (IsEditorKeyDown(Platform::Key::E)) move.y += 1.0f;
            if (IsEditorKeyDown(Platform::Key::Q)) move.y -= 1.0f;
            const float speed = m_ortho3DHalfHeight * (fast ? 4.5f : 1.5f);
            if (move.Length() > 0.0f) {
                m_editorCamera.Move(move.Normalized() * (speed * deltaTime));
            }
        } else {
            const float speed = fast ? 24.0f : 8.0f;
            if (IsEditorKeyDown(Platform::Key::W)) move = move + forward;
            if (IsEditorKeyDown(Platform::Key::S)) move = move - forward;
            if (IsEditorKeyDown(Platform::Key::D)) move = move + right;
            if (IsEditorKeyDown(Platform::Key::A)) move = move - right;
            if (IsEditorKeyDown(Platform::Key::E)) move.y += 1.0f;
            if (IsEditorKeyDown(Platform::Key::Q)) move.y -= 1.0f;
            if (move.Length() > 0.0f) {
                m_editorCamera.Move(move.Normalized() * (speed * deltaTime));
            }
        }
    } else if (viewportHovered && middleHeld) {
        // 中マウスドラッグで平行移動（パン）。シーンがマウスについてくる向きに動かす。
        const Core::Vec3 forward = m_editorCamera.GetForward();
        const Core::Vec3 right = m_editorCamera.GetRight();
        const Core::Vec3 up = Core::Vec3Cross(forward, right);
        float panScale;
        if (m_editorOrtho) {
            // 平行投影では表示範囲からワールド/ピクセルを正確に求める。
            panScale = m_viewportHeight > 0.0f
                           ? (m_ortho3DHalfHeight * 2.0f) / m_viewportHeight
                           : 0.01f;
        } else {
            // 遠くにいるほど速く動くよう、原点からの距離で速度を調整する。
            const float distance = m_editorCamera.GetPosition().Length();
            panScale = 0.004f + distance * 0.0015f;
        }
        m_editorCamera.Move(right * (-mouseDelta.x * panScale) + up * (mouseDelta.y * panScale));
    }
    // ホイールはSceneビュー上ならいつでも効く（ギズモ操作中を除く）。
    // 透視では前後移動、平行投影では表示範囲のズームになる。
    const float wheel = GetEditorMouseWheel();
    if (viewportHovered && !ImGuizmo::IsUsing() && wheel != 0.0f) {
        if (m_editorOrtho) {
            m_ortho3DHalfHeight =
                std::clamp(m_ortho3DHalfHeight * std::pow(0.9f, wheel), 0.1f, 500.0f);
            m_viewDistance = DistanceForOrthoHalfHeight(m_ortho3DHalfHeight, kEditorFovY);
        } else {
            m_editorCamera.Move(m_editorCamera.GetForward() * (wheel * 1.5f));
            m_viewDistance = std::clamp(m_viewDistance - wheel * 1.5f, 0.5f, 1000.0f);
        }
    }
}

void EditorScene::PickEntityAtMouse() {
    if (m_viewportWidth <= 0.0f || m_viewportHeight <= 0.0f) {
        return;
    }
    const Core::Vec2 mouse = GetEditorMousePosition();
    float ndcX = 0.0f;
    float ndcY = 0.0f;
    ViewportNdcFromPoint(mouse.x, mouse.y,
                         {m_viewportPosX, m_viewportPosY, m_viewportWidth, m_viewportHeight},
                         ndcX, ndcY);
    const float aspect = m_viewportWidth / m_viewportHeight;

    // Sceneビューのエディタカメラのビュー投影を逆変換してレイを作る。
    // 透視・平行のどちらでも近平面点→遠平面点の方向で求まる。
    Core::Mat4 view;
    Core::Mat4 projection;
    bool orthographic = false;
    GetViewportViewProjection(aspect, view, projection, orthographic);
    const Core::Mat4 inverseViewProjection =
        Core::Mat4Inverse(Core::Mat4Multiply(view, projection));
    const Core::Vec3 nearPoint = UnprojectNdc(inverseViewProjection, ndcX, ndcY, 0.0f);
    const Core::Vec3 farPoint = UnprojectNdc(inverseViewProjection, ndcX, ndcY, 1.0f);
    const Core::Vec3 origin = nearPoint;
    const Core::Vec3 rayDir = (farPoint - nearPoint).Normalized();

    std::uint32_t bestId = 0;
    float bestT = 1e9f;
    for (const Engine::Entity& entity : m_scene.GetEntities()) {
        if (!entity.meshRenderer && !entity.spriteRenderer) {
            continue;
        }
        const Core::Mat4 world = m_scene.GetWorldMatrix(entity);
        const Core::Vec3 center{world.m[3][0], world.m[3][1], world.m[3][2]};
        const float scaleX = Core::Vec3{world.m[0][0], world.m[0][1], world.m[0][2]}.Length();
        const float scaleY = Core::Vec3{world.m[1][0], world.m[1][1], world.m[1][2]}.Length();
        const float scaleZ = Core::Vec3{world.m[2][0], world.m[2][1], world.m[2][2]}.Length();

        float t = -1.0f;
        if (entity.spriteRenderer) {
            // スプライト四角形（XY平面）との交差で判定する。
            const Core::Vec3 normal =
                Core::Mat4TransformDirection(world, {0.0f, 0.0f, 1.0f}).Normalized();
            const float denom = Core::Vec3Dot(rayDir, normal);
            if (std::abs(denom) > 1e-6f) {
                const float planeT = Core::Vec3Dot(center - origin, normal) / denom;
                if (planeT > 0.0f) {
                    const Core::Vec3 hit = origin + rayDir * planeT;
                    const Core::Vec3 offset = hit - center;
                    const Core::Vec3 rightAxis =
                        Core::Mat4TransformDirection(world, {1.0f, 0.0f, 0.0f}).Normalized();
                    const Core::Vec3 upAxis =
                        Core::Mat4TransformDirection(world, {0.0f, 1.0f, 0.0f}).Normalized();
                    if (std::abs(Core::Vec3Dot(offset, rightAxis)) <=
                            0.5f * entity.spriteRenderer->size.x * scaleX &&
                        std::abs(Core::Vec3Dot(offset, upAxis)) <=
                            0.5f * entity.spriteRenderer->size.y * scaleY) {
                        t = planeT;
                    }
                }
            }
        }
        if (entity.meshRenderer && entity.meshRenderer->mesh == Engine::MeshType::Plane) {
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
                        std::abs(Core::Vec3Dot(offset, forwardAxis)) <= 0.5f * scaleZ &&
                        (t < 0.0f || planeT < t)) {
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
                if (sphereT > 0.0f && (t < 0.0f || sphereT < t)) {
                    t = sphereT;
                }
            }
        }

        if (t > 0.0f && t < bestT) {
            bestT = t;
            bestId = entity.id;
        }
    }
    // Ctrl/Shift+クリックは選択の追加/解除、通常クリックは単一選択。
    // 空き領域の通常クリックは全解除し、修飾キー付きでは選択を維持する。
    const bool toggle = IsEditorKeyDown(Platform::Key::LeftControl) ||
                        IsEditorKeyDown(Platform::Key::RightControl) ||
                        IsEditorKeyDown(Platform::Key::LeftShift) ||
                        IsEditorKeyDown(Platform::Key::RightShift);
    if (bestId == 0) {
        if (!toggle) {
            ClearSelection();
        }
        return;
    }
    if (toggle) {
        ToggleSelection(bestId);
    } else {
        SetSingleSelection(bestId);
    }
    m_selectionAnchorId = bestId;
}

void EditorScene::SetSingleSelection(std::uint32_t id) {
    m_selectedIds.clear();
    if (id != 0) {
        m_selectedIds.push_back(id);
    }
}

void EditorScene::ClearSelection() {
    m_selectedIds.clear();
    m_selectionAnchorId = 0;
    m_hierarchyPendingCollapseId = 0;
}

void EditorScene::ToggleSelection(std::uint32_t id) {
    const auto it = std::find(m_selectedIds.begin(), m_selectedIds.end(), id);
    if (it != m_selectedIds.end()) {
        m_selectedIds.erase(it);
    } else {
        m_selectedIds.push_back(id);
    }
}

void EditorScene::PruneSelection() {
    std::erase_if(m_selectedIds,
                  [this](std::uint32_t id) { return m_scene.FindEntity(id) == nullptr; });
    if (m_selectionAnchorId != 0 && m_scene.FindEntity(m_selectionAnchorId) == nullptr) {
        m_selectionAnchorId = 0;
    }
    if (m_hierarchyPendingCollapseId != 0 &&
        m_scene.FindEntity(m_hierarchyPendingCollapseId) == nullptr) {
        m_hierarchyPendingCollapseId = 0;
    }
}

std::vector<std::uint32_t> EditorScene::SelectionRoots() const {
    std::unordered_map<std::uint32_t, std::uint32_t> parentById;
    parentById.reserve(m_scene.GetEntities().size());
    for (const Engine::Entity& entity : m_scene.GetEntities()) {
        parentById[entity.id] = entity.parentId;
    }
    return ComputeSelectionRoots(m_selectedIds, parentById);
}

void EditorScene::DeleteSelection() {
    if (m_playing || m_selectedIds.empty()) {
        return;
    }
    // 親子同時選択でも子孫は親の削除で一緒に消えるため、ルートだけを消す。
    for (std::uint32_t id : SelectionRoots()) {
        m_scene.DestroyEntity(id);
    }
    ClearSelection();
}

SphereBounds EditorScene::ComputeSelectionBounds() {
    SphereBounds bounds;
    if (m_selectedIds.empty()) {
        return bounds;
    }
    const std::unordered_set<std::uint32_t> selected(m_selectedIds.begin(),
                                                     m_selectedIds.end());
    // 親の対応表で辿る（FindEntity の線形探索が連鎖すると大きなシーンで遅くなる）。
    std::unordered_map<std::uint32_t, std::uint32_t> parentById;
    parentById.reserve(m_scene.GetEntities().size());
    for (const Engine::Entity& entity : m_scene.GetEntities()) {
        parentById.emplace(entity.id, entity.parentId);
    }
    for (const Engine::Entity& entity : m_scene.GetEntities()) {
        // 選択エンティティ自身か、その子孫か（親をたどって判定する）。
        bool inSelection = false;
        std::uint32_t cursorId = entity.id;
        for (std::size_t depth = 0; depth <= m_scene.GetEntities().size(); ++depth) {
            if (selected.find(cursorId) != selected.end()) {
                inSelection = true;
                break;
            }
            const auto it = parentById.find(cursorId);
            if (it == parentById.end() || it->second == 0) {
                break;
            }
            cursorId = it->second;
        }
        if (!inSelection) {
            continue;
        }
        const Core::Mat4 world = m_scene.GetWorldMatrix(entity);
        const float worldScale = std::max(
            {Core::Vec3{world.m[0][0], world.m[0][1], world.m[0][2]}.Length(),
             Core::Vec3{world.m[1][0], world.m[1][1], world.m[1][2]}.Length(),
             Core::Vec3{world.m[2][0], world.m[2][1], world.m[2][2]}.Length()});
        Core::Vec3 localCenter{};
        float localRadius = 0.5f;
        if (entity.meshRenderer &&
            m_sceneRenderer.GetMeshBounds(entity, localCenter, localRadius)) {
            // メッシュのモデル空間バウンディング球をワールドへ移す。
        } else if (entity.spriteRenderer) {
            localRadius = 0.5f * std::max(entity.spriteRenderer->size.x,
                                          entity.spriteRenderer->size.y);
        }
        SphereBounds entityBounds;
        entityBounds.center = Core::Mat4TransformPoint(world, localCenter);
        entityBounds.radius = localRadius * std::max(worldScale, 0.01f);
        entityBounds.valid = true;
        bounds = MergeSphereBounds(bounds, entityBounds);
    }
    return bounds;
}

namespace {

// エンティティ1件のローカル境界（箱）を求める。境界が取れなければ false。
// プリミティブは正確な大きさ、カスタムモデルはバウンディング球由来の箱
// （球を包む箱のため実際の見た目より少し大きい）を使う。
bool LocalBoxForEntity(Engine::SceneRenderer& renderer, const Engine::Entity& entity,
                       Core::Vec3& outMin, Core::Vec3& outMax) {
    if (entity.meshRenderer) {
        switch (entity.meshRenderer->mesh) {
        case Engine::MeshType::Cube:
        case Engine::MeshType::Cylinder:
        case Engine::MeshType::Sphere:
            outMin = {-0.5f, -0.5f, -0.5f};
            outMax = {0.5f, 0.5f, 0.5f};
            return true;
        case Engine::MeshType::Plane:
            outMin = {-0.5f, 0.0f, -0.5f};
            outMax = {0.5f, 0.0f, 0.5f};
            return true;
        case Engine::MeshType::Custom: {
            Core::Vec3 center{};
            float radius = 0.0f;
            if (!renderer.GetMeshBounds(entity, center, radius)) {
                return false;
            }
            outMin = center - Core::Vec3{radius, radius, radius};
            outMax = center + Core::Vec3{radius, radius, radius};
            return true;
        }
        }
        return false;
    }
    if (entity.spriteRenderer) {
        const float halfX = entity.spriteRenderer->size.x * 0.5f;
        const float halfY = entity.spriteRenderer->size.y * 0.5f;
        outMin = {-halfX, -halfY, 0.0f};
        outMax = {halfX, halfY, 0.0f};
        return true;
    }
    return false;
}

// 整列の軸名（Undoラベル用）。
const char* AlignAxisLabel(AlignAxis axis) {
    return axis == AlignAxis::X ? "X軸" : (axis == AlignAxis::Y ? "Y軸" : "Z軸");
}

// 整列の揃え方名（Undoラベル用）。
const char* AlignModeLabel(AlignMode mode) {
    return mode == AlignMode::Min
               ? "最小端揃え"
               : (mode == AlignMode::Max ? "最大端揃え" : "中央揃え");
}

} // namespace

AlignBounds EditorScene::ComputeAlignBounds(std::uint32_t rootId) {
    AlignBounds bounds;
    const Engine::Entity* root = m_scene.FindEntity(rootId);
    if (!root) {
        return bounds;
    }
    // ルートとその子孫の見た目の境界をまとめる（移動で一緒に動く範囲）。
    // 親をたどる判定は対応表で行う（FindEntity の線形探索を連鎖させない）。
    std::unordered_map<std::uint32_t, std::uint32_t> parentById;
    parentById.reserve(m_scene.GetEntities().size());
    for (const Engine::Entity& entity : m_scene.GetEntities()) {
        parentById.emplace(entity.id, entity.parentId);
    }
    for (const Engine::Entity& entity : m_scene.GetEntities()) {
        bool inSubtree = false;
        std::uint32_t cursorId = entity.id;
        for (std::size_t depth = 0; depth <= m_scene.GetEntities().size(); ++depth) {
            if (cursorId == rootId) {
                inSubtree = true;
                break;
            }
            const auto it = parentById.find(cursorId);
            if (it == parentById.end() || it->second == 0) {
                break;
            }
            cursorId = it->second;
        }
        if (!inSubtree) {
            continue;
        }
        Core::Vec3 localMin{};
        Core::Vec3 localMax{};
        if (!LocalBoxForEntity(m_sceneRenderer, entity, localMin, localMax)) {
            continue;
        }
        bounds = MergeAlignBounds(
            bounds, WorldAabbFromLocalBox(m_scene.GetWorldMatrix(entity), localMin, localMax));
    }
    if (!bounds.valid) {
        // 見た目の境界が無い（空オブジェクト等）場合はピボット位置を基準にする。
        const Core::Vec3 position = m_scene.GetWorldPosition(*root);
        bounds.min = position;
        bounds.max = position;
        bounds.valid = true;
    }
    return bounds;
}

bool EditorScene::ApplyAlignDeltas(const std::vector<AlignItem>& items,
                                   const std::vector<float>& deltas, AlignAxis axis,
                                   const std::string& undoLabel) {
    if (items.empty() || items.size() != deltas.size()) {
        return false;
    }
    bool anyMove = false;
    for (float delta : deltas) {
        if (std::abs(delta) > 1e-6f) {
            anyMove = true;
            break;
        }
    }
    if (!anyMove) {
        return true; // すでに揃っている場合は履歴に積まない
    }
    // 適用前に全対象の新しいローカル位置を求める。1件でも変換できなければ
    // シーンを変更せずに中止する（半端に動いた状態を作らない）。
    // 対象は選択ルート同士で親子関係に無いため、親のワールド行列は
    // 適用中も変わらない。
    struct PendingMove {
        Engine::Entity* entity = nullptr;
        Core::Vec3 localPosition{};
    };
    std::vector<PendingMove> pending;
    pending.reserve(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        Engine::Entity* entity = m_scene.FindEntity(items[i].id);
        if (!entity) {
            return false;
        }
        Core::Vec3 targetWorld = items[i].worldPosition;
        if (axis == AlignAxis::X) {
            targetWorld.x += deltas[i];
        } else if (axis == AlignAxis::Y) {
            targetWorld.y += deltas[i];
        } else {
            targetWorld.z += deltas[i];
        }
        const Engine::Entity* parent = m_scene.FindEntity(entity->parentId);
        Core::Vec3 localPosition{};
        if (!ComputeNewLocalPosition(parent ? m_scene.GetWorldMatrix(*parent)
                                            : Core::Mat4Identity(),
                                     parent != nullptr, targetWorld, localPosition)) {
            Core::LogWarning("Editor: align failed (parent transform of entity " +
                             std::to_string(entity->id) + " cannot be converted)");
            ShowResult("Align Failed",
                       "Could not align the selection because a parent transform "
                       "cannot be converted (for example, a zero scale).");
            return false;
        }
        pending.push_back(PendingMove{entity, localPosition});
    }
    // 未確定の編集があれば先に確定し、整列を独立した1操作として積む。
    CommitUndoIfChanged();
    const std::string beforeJson = m_scene.Serialize();
    for (const PendingMove& move : pending) {
        move.entity->transform.position = move.localPosition;
    }
    const std::string afterJson = m_scene.Serialize();
    if (afterJson == beforeJson) {
        return true;
    }
    m_undoHistory.PushSnapshot(beforeJson, undoLabel, CurrentMaterialAuxiliary());
    m_undoHistory.SetLastCommitted(afterJson, CurrentMaterialAuxiliary());
    // 対象が差し替わったため、ギズモの開始状態を取り直す。
    m_gizmoDragging = false;
    m_multiDragSession.End();
    Core::LogInfo("Editor: aligned selection (" + std::to_string(pending.size()) +
                  " entit(ies))");
    return true;
}

void EditorScene::AlignSelection(AlignAxis axis, AlignMode mode) {
    if (m_playing) {
        return;
    }
    const std::vector<std::uint32_t> roots = SelectionRoots();
    if (roots.size() < 2) {
        return;
    }
    std::vector<AlignItem> items;
    items.reserve(roots.size());
    for (std::uint32_t id : roots) {
        const Engine::Entity* entity = m_scene.FindEntity(id);
        if (!entity) {
            return;
        }
        AlignItem item;
        item.id = id;
        item.worldPosition = m_scene.GetWorldPosition(*entity);
        item.bounds = ComputeAlignBounds(id);
        items.push_back(item);
    }
    const std::vector<float> deltas = ComputeAlignDeltas(items, axis, mode);
    if (deltas.empty()) {
        return;
    }
    const std::string label = std::string("整列（") + AlignAxisLabel(axis) + "・" +
                              AlignModeLabel(mode) + "）";
    ApplyAlignDeltas(items, deltas, axis, label);
}

void EditorScene::DistributeSelection(AlignAxis axis) {
    if (m_playing) {
        return;
    }
    const std::vector<std::uint32_t> roots = SelectionRoots();
    if (roots.size() < 3) {
        return;
    }
    std::vector<AlignItem> items;
    items.reserve(roots.size());
    for (std::uint32_t id : roots) {
        const Engine::Entity* entity = m_scene.FindEntity(id);
        if (!entity) {
            return;
        }
        AlignItem item;
        item.id = id;
        item.worldPosition = m_scene.GetWorldPosition(*entity);
        item.bounds = ComputeAlignBounds(id);
        items.push_back(item);
    }
    const std::vector<float> deltas = ComputeDistributeDeltas(items, axis);
    if (deltas.empty()) {
        return;
    }
    const std::string label = std::string("等間隔配置（") + AlignAxisLabel(axis) + "）";
    ApplyAlignDeltas(items, deltas, axis, label);
}

void EditorScene::FocusSelected() {
    if (m_playing || m_selectedIds.empty()) {
        return;
    }
    // ギズモドラッグ中はカメラを跳ばさない（ドラッグが暴れるため）。
    if (ImGuizmo::IsUsing()) {
        return;
    }
    CancelViewTransition(); // フォーカス移動と補間を競合させない
    const SphereBounds bounds = ComputeSelectionBounds();
    if (!bounds.valid || !std::isfinite(bounds.center.x) || !std::isfinite(bounds.center.y) ||
        !std::isfinite(bounds.center.z) || !std::isfinite(bounds.radius)) {
        return;
    }
    constexpr float kFocusMargin = 1.15f; // 画面端に余白を残す
    const float aspect =
        m_viewportHeight > 0.0f ? m_viewportWidth / m_viewportHeight : 1.0f;
    if (m_viewport2D) {
        m_camera2DCenter = {bounds.center.x, bounds.center.y};
        m_orthoHalfHeight = std::clamp(
            ComputeOrthoHalfHeight(bounds.radius, aspect) * kFocusMargin, 0.5f, 100.0f);
        return;
    }
    float distance = ComputeFocusDistance(bounds.radius, kEditorFovY, aspect) * kFocusMargin;
    if (m_editorOrtho) {
        // 平行投影では表示範囲の上限に収まる距離まで寄せる（注視点はずらさない）。
        distance = std::min(distance, MaxOrthoViewDistance(kEditorFovY));
    }
    // 現在の向き（yaw/pitch）を保ったまま、対象が正面に来る位置へ移る。
    m_editorCamera.SetPosition(bounds.center - m_editorCamera.GetForward() * distance);
    // 注視点までの距離を更新する（軸方向ビューと投影換算の基準になる）。
    // 平行投影中は表示範囲も合わせて、対象が同じ大きさに収まるようにする。
    m_viewDistance = distance;
    if (m_editorOrtho) {
        m_ortho3DHalfHeight = std::clamp(OrthoHalfHeightForDistance(distance, kEditorFovY),
                                         0.1f, 500.0f);
    }
}

std::string EditorScene::CurrentBookmarkSceneKey() const {
    if (m_scenePath.empty()) {
        return {}; // 未保存シーン分はメモリ上だけに保持する
    }
    std::string relativeUtf8;
    if (TryMakeProjectRelativePath(std::filesystem::path(m_scenePath),
                                   std::filesystem::path(GetProjectDirectory()), relativeUtf8)) {
        return relativeUtf8;
    }
    // プロジェクト外のシーンは絶対パスをキーにする。
    return WideToUtf8(m_scenePath);
}

SceneCameraBookmarks& EditorScene::CurrentSceneBookmarks() {
    return m_cameraBookmarks[m_bookmarkSceneKey];
}

void EditorScene::RefreshCameraBookmarkScene() {
    namespace fs = std::filesystem;
    const fs::path filePath = fs::path(GetProjectDirectory()) / L".mudx" / L"editor_views.json";
    if (filePath.wstring() != m_bookmarksFilePath) {
        // 保存先（プロジェクト）が変わったら読み直す。未保存シーン分は引き継ぐ。
        SceneCameraBookmarks unsaved;
        const auto unsavedIt = m_cameraBookmarks.find("");
        if (unsavedIt != m_cameraBookmarks.end()) {
            unsaved = unsavedIt->second;
        }
        m_cameraBookmarks.clear();
        std::string text;
        if (ReadTextFile(filePath.wstring(), text) &&
            !DeserializeCameraBookmarks(text, m_cameraBookmarks)) {
            // 壊れたファイルでは空で起動する（エディタ自体は止めない）。
            Core::LogWarning("Editor: camera bookmarks file is invalid, starting empty");
        }
        if (!IsSceneCameraBookmarksEmpty(unsaved)) {
            m_cameraBookmarks[""] = unsaved;
        }
        m_bookmarksFilePath = filePath.wstring();
    }
    const std::string key = CurrentBookmarkSceneKey();
    if (key != m_bookmarkSceneKey) {
        // 未保存シーンで作ったブックマークは、保存先が決まったらそちらへ移す。
        if (m_bookmarkSceneKey.empty() && !key.empty()) {
            const auto it = m_cameraBookmarks.find("");
            if (it != m_cameraBookmarks.end()) {
                if (m_cameraBookmarks.find(key) == m_cameraBookmarks.end()) {
                    m_cameraBookmarks[key] = it->second;
                }
                m_cameraBookmarks.erase(it);
                SaveCameraBookmarks();
            }
        }
        m_bookmarkSceneKey = key;
        CancelViewTransition();
        m_bookmarkUiState.renameIndex = -1;
    }
}

void EditorScene::SaveCameraBookmarks() {
    namespace fs = std::filesystem;
    if (m_bookmarksFilePath.empty()) {
        return;
    }
    std::error_code error;
    fs::create_directories(fs::path(m_bookmarksFilePath).parent_path(), error);
    if (!WriteTextFile(m_bookmarksFilePath, SerializeCameraBookmarks(m_cameraBookmarks))) {
        Core::LogWarning("Editor: could not save camera bookmarks file");
    }
}

EditorViewState EditorScene::CaptureEditorView() const {
    EditorViewState view;
    view.is2D = m_viewport2D;
    view.position = m_editorCamera.GetPosition();
    view.yaw = m_editorCamera.GetYaw();
    view.pitch = m_editorCamera.GetPitch();
    view.center2D = m_camera2DCenter;
    view.orthoHalfHeight = m_orthoHalfHeight;
    view.ortho3D = m_editorOrtho;
    view.ortho3DHalfHeight = m_ortho3DHalfHeight;
    view.viewDistance = m_viewDistance;
    return view;
}

void EditorScene::ApplyEditorView(const EditorViewState& view) {
    m_viewport2D = view.is2D;
    m_editorCamera.SetPosition(view.position);
    m_editorCamera.SetYawPitch(view.yaw, view.pitch);
    m_camera2DCenter = view.center2D;
    m_orthoHalfHeight = std::clamp(view.orthoHalfHeight, 0.5f, 100.0f);
    m_editorOrtho = view.ortho3D;
    m_ortho3DHalfHeight = std::clamp(view.ortho3DHalfHeight, 0.1f, 500.0f);
    // 注視点距離も視点と一緒に復元する（透視ブックマーク呼び出し後に
    // 軸方向ビューが古い距離で回らないようにするため）。
    m_viewDistance = std::clamp(view.viewDistance, 0.1f, 1000.0f);
    if (view.ortho3D) {
        // 平行投影の表示範囲から注視点までの距離を合わせ直す
        // （透視へ戻したときに同じ大きさで見えるように）。
        m_viewDistance = DistanceForOrthoHalfHeight(m_ortho3DHalfHeight, kEditorFovY);
    }
}

void EditorScene::GoToEditorView(const EditorViewState& view) {
    if (m_playing) {
        return;
    }
    // ブックマーク呼び出しでは軸方向の確定は行わない（軸から外れる扱い）。
    m_currentAxisView = AxisView::None;
    m_pendingAxisView = AxisView::None;
    EditorViewState current = CaptureEditorView();
    if (EditorViewStatesEqual(current, view)) {
        m_viewTransition.Cancel();
        ApplyEditorView(view);
        return;
    }
    if (view.ortho3D && !current.ortho3D) {
        // 透視→平行の切り替えで大きさが跳ばないよう、補間の開始側の
        // 表示範囲を現在の距離換算に合わせる。
        current.ortho3DHalfHeight = OrthoHalfHeightForDistance(m_viewDistance, kEditorFovY);
    }
    // 0.25秒の補間で滑らかに移動する（補間中の入力で中断できる）。
    m_viewTransition.Start(current, view, 0.25f);
}

void EditorScene::CancelViewTransition() {
    if (m_viewTransition.active) {
        m_currentAxisView = AxisView::None; // 補間途中の視点は軸方向に合っていない
    }
    m_viewTransition.Cancel();
    m_pendingAxisView = AxisView::None;
}

void EditorScene::GoToAxisView(AxisView view) {
    if (m_playing || m_viewport2D || view == AxisView::None) {
        return;
    }
    // 注視点と距離を決める。選択があればその中心を注視点とし、
    // 現在の距離を保つ。選択が無ければ前方 m_viewDistance の点を注視点とする。
    // 距離は平行投影の範囲に収める（表示範囲の上限で注視点がずれないように）。
    Core::Vec3 pivot;
    float distance = m_viewDistance;
    const SphereBounds bounds = ComputeSelectionBounds();
    if (bounds.valid && std::isfinite(bounds.center.x) && std::isfinite(bounds.center.y) &&
        std::isfinite(bounds.center.z)) {
        pivot = bounds.center;
        distance = std::max((m_editorCamera.GetPosition() - pivot).Length(), 1.0f);
    } else {
        pivot = m_editorCamera.GetPosition() + m_editorCamera.GetForward() * distance;
    }
    distance = std::clamp(distance, 1.0f, MaxOrthoViewDistance(kEditorFovY));
    m_viewDistance = distance;

    EditorViewState current = CaptureEditorView();
    // 平行投影への切り替えで大きさが跳ばないよう、開始側の表示範囲を合わせる。
    current.ortho3DHalfHeight = OrthoHalfHeightForDistance(distance, kEditorFovY);
    current.viewDistance = distance;
    const EditorViewState target =
        ComputeAxisViewState(current, pivot, distance, view, kEditorFovY);
    if (EditorViewStatesEqual(CaptureEditorView(), target)) {
        m_viewTransition.Cancel();
        ApplyEditorView(target);
        m_currentAxisView = view;
        m_pendingAxisView = AxisView::None;
        return;
    }
    // 注視点まわりの円弧で回る（途中で注視点が画面中央から外れない）。
    // 軸方向は補間が完了した時点で確定する。
    m_pendingAxisView = view;
    m_viewTransition.StartPivot(current, target, pivot, 0.25f);
}

void EditorScene::ToggleEditorProjection() {
    if (m_playing || m_viewport2D) {
        return;
    }
    CancelViewTransition();
    if (m_editorOrtho) {
        // 平行→透視: 表示範囲から距離を換算し、注視点が同じ大きさで見えるようにする。
        m_viewDistance = DistanceForOrthoHalfHeight(m_ortho3DHalfHeight, kEditorFovY);
        m_editorOrtho = false;
    } else {
        // 透視→平行: 現在の距離で同じ高さが見える表示範囲にする。
        // 距離が平行投影の範囲を超える場合は、注視点を保ったまま寄せる。
        const float maxDistance = MaxOrthoViewDistance(kEditorFovY);
        if (m_viewDistance > maxDistance) {
            const Core::Vec3 pivot =
                m_editorCamera.GetPosition() + m_editorCamera.GetForward() * m_viewDistance;
            m_viewDistance = maxDistance;
            m_editorCamera.SetPosition(pivot - m_editorCamera.GetForward() * m_viewDistance);
        }
        m_ortho3DHalfHeight = std::clamp(OrthoHalfHeightForDistance(m_viewDistance, kEditorFovY),
                                         0.1f, 500.0f);
        m_editorOrtho = true;
    }
}

bool EditorScene::IsMouseOverAxisGizmo() const {
    if (!m_axisGizmoVisible) {
        return false;
    }
    const Core::Vec2 mouse = GetEditorMousePosition();
    return mouse.x >= m_axisGizmoMinX && mouse.x < m_axisGizmoMaxX &&
           mouse.y >= m_axisGizmoMinY && mouse.y < m_axisGizmoMaxY;
}

void EditorScene::UpdateViewTransition(float deltaTime) {
    if (!m_viewTransition.active) {
        return;
    }
    // 補間中に入力があったら中断し、その場の視点に留まる。
    bool interrupted = false;
    // ギズモドラッグ中は補間を止める（カメラが動くとドラッグが暴れるため）。
    if (ImGuizmo::IsUsing()) {
        interrupted = true;
    }
    if (m_viewportHovered && IsMouseInViewport()) {
        if (IsEditorMousePressed(Platform::MouseButton::Left) ||
            IsEditorMousePressed(Platform::MouseButton::Right) ||
            IsEditorMousePressed(Platform::MouseButton::Middle)) {
            interrupted = true;
        }
        // 補間開始前からボタンを押したままドラッグしている場合も中断する
        // （押下エッジが無いため上の判定だけでは拾えない）。
        const Core::Vec2 mouseDelta = GetEditorMouseDelta();
        if ((IsEditorMouseDown(Platform::MouseButton::Right) ||
             IsEditorMouseDown(Platform::MouseButton::Middle)) &&
            (mouseDelta.x != 0.0f || mouseDelta.y != 0.0f)) {
            interrupted = true;
        }
        if (GetEditorMouseWheel() != 0.0f) {
            interrupted = true;
        }
        if (IsEditorMouseDown(Platform::MouseButton::Right) &&
            (IsEditorKeyDown(Platform::Key::W) || IsEditorKeyDown(Platform::Key::A) ||
             IsEditorKeyDown(Platform::Key::S) || IsEditorKeyDown(Platform::Key::D) ||
             IsEditorKeyDown(Platform::Key::Q) || IsEditorKeyDown(Platform::Key::E))) {
            interrupted = true;
        }
    }
    if (interrupted) {
        CancelViewTransition();
        return;
    }
    ApplyEditorView(m_viewTransition.Advance(deltaTime));
    if (!m_viewTransition.active) {
        // 補間が完了した時点で軸方向を確定する。
        m_currentAxisView = m_pendingAxisView;
        m_pendingAxisView = AxisView::None;
    }
}

void EditorScene::SaveBookmarkSlot(int slot) {
    if (m_playing) {
        return;
    }
    SetBookmarkSlot(CurrentSceneBookmarks(), slot, CaptureEditorView());
    SaveCameraBookmarks();
    Core::LogInfo("Editor: camera bookmark slot " + std::to_string(slot) + " saved");
}

void EditorScene::RecallBookmarkSlot(int slot) {
    if (m_playing) {
        return;
    }
    const EditorViewState* view = GetBookmarkSlot(CurrentSceneBookmarks(), slot);
    if (!view) {
        Core::LogInfo("Editor: camera bookmark slot " + std::to_string(slot) + " is empty");
        return;
    }
    GoToEditorView(*view);
}

void EditorScene::FrameUpdate(float deltaTime) {
    // フレーム間隔を統計表示用に実測する。エンジン側の deltaTime は
    // 0.25秒でクランプされており、長いヒッチが250msとして記録されて
    // しまうため、steady_clock で自前に測る。
    const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    if (m_hasLastFrameTime) {
        m_frameStats.AddSample(
            std::chrono::duration<float, std::milli>(now - m_lastFrameTime).count());
    }
    m_lastFrameTime = now;
    m_hasLastFrameTime = true;
    // アニメーションとパーティクルはシミュレーション時間で進める。
    // Play中は一時停止・コマ送り・時間倍率が効き（一時停止中は0、
    // コマ送り時は1ステップ分）、編集プレビューでは実時間で進める。
    const float simulationTime = m_playing ? m_engine->GetFrameSimulationTime() : deltaTime;
    m_particleSystem.Update(m_scene, simulationTime);
    // ルートモーションのエンティティ移動はPlay中のみ適用する
    // （編集プレビューではその場再生として見せ、シーンを書き換えない）。
    m_animationSystem.SetApplyRootMotionToEntities(m_playing);
    m_animationSystem.Update(m_scene, simulationTime);
    UpdateAnimationPreviewStopConditions();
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
        // ゲーム入力の振り分けを先に決める（転送の注入先とステップ側の
        // 可否に効くため）。Gameパネルへのホバー/フォーカスで判定し、
        // Sceneビューや他パネルの操作がゲームへ漏れないようにする。
        UpdateGameInputRouting();
        // プラットフォームウィンドウ内のGameパネルへフォーカスがあるときは、
        // ImGui側の入力をゲーム入力へ転送する（固定ステップより前に行う）。
        ForwardPlatformGameInput();
        // 画面固定UIのボタン判定（Gameパネル上で行う）。
        UpdateScreenUiPlay();
        // Play中もSceneビューでの選択（ピッキング）を受け付け、Inspectorと
        // ギズモで値を試せるようにする。構造変更・Undo・保存ショートカットは
        // 無効のまま。画面固定UIはGame側で判定するため、Scene側のクリックは
        // UI消費で止めない。編集モードと同じくImGui側のクリックも見る
        // （プラットフォームウィンドウへフォーカスが移った最初のクリックを
        // 取りこぼさないため）。
        if (m_viewportHovered && IsMouseInViewport() && !ImGuizmo::IsOver() &&
            !ImGuizmo::IsUsing() && IsEditorMousePressed(Platform::MouseButton::Left)) {
            PickEntityAtMouse();
        }
        // Sceneビューのエディタカメラ操作（右ホールド飛行・ギズモ切替キー等）。
        // ゲーム入力が有効な間（Game側を操作中）は行わない
        // （WASDやマウス移動量が両方へ届くのを防ぐ）。
        if (!m_engine->GetInput().IsGameInputEnabled()) {
            UpdateEditorCamera(deltaTime);
        }
        // Play制御ショートカット（割り当て表経由、文字入力中はImGui側を優先）。
        if (ShortcutPressed("play_toggle")) {
            StopPlay();
            return;
        }
        if (ShortcutPressed("toggle_pause")) {
            SetPlayPaused(!m_paused);
        }
        if (ShortcutPressed("step_frame")) {
            RequestStepFrame();
        }
        return;
    }

    // ブックマーク呼び出しの補間を進める（入力があれば中断して通常操作へ渡す）。
    UpdateViewTransition(deltaTime);
    UpdateEditorCamera(deltaTime);
    // シーンの自動保存（Play中は上の分岐で戻るため、ここは編集モードのみ）。
    UpdateAutosave(deltaTime);

    ImGuiIO& io = ImGui::GetIO();
    // 画面固定UI要素を掴んだ場合はそちらの選択・ドラッグを優先する。
    const bool uiHandled = HandleUiElementPickingAndDrag();
    // ImGuizmo の IsOver/IsUsing は前フレームの描画結果を指すが、
    // ギズモのホバー状態は急には変わらないため実用上問題ない。
    if (!uiHandled && m_viewportHovered && IsMouseInViewport() && !ImGuizmo::IsOver() &&
        !ImGuizmo::IsUsing() && !IsMouseOverAxisGizmo() &&
        IsEditorMousePressed(Platform::MouseButton::Left)) {
        PickEntityAtMouse();
    }

    // 編集ショートカット（割り当て表経由。文字入力中はImGui側の操作を優先する）。
    // Play開始したらこのフレームの編集操作は行わない。
    if (ShortcutPressed("play_toggle")) {
        StartPlay();
        return;
    }
    // ドラッグ操作中はシーンを書き換えるショートカットを発火させない。
    // ドラッグ途中でUndo等が割り込むと、ドラッグの開始状態と食い違って
    // 結果が壊れるため（離してから操作すれば通常どおり効く）。
    const bool dragActive = IsDragInteractionActive();
    if (!dragActive && ShortcutPressed("undo")) {
        Undo();
    }
    if (!dragActive && (ShortcutPressed("redo") || ShortcutPressed("redo_alt"))) {
        Redo();
    }
    if (ShortcutPressed("save_scene")) {
        SaveScene(false);
    }
    if (!dragActive && ShortcutPressed("duplicate")) {
        DuplicateSelected();
    }
    // 削除は、ウィジェットがキーボードを使っている間も発火させない（従来どおり）。
    if (!dragActive && !m_selectedIds.empty() && !io.WantCaptureKeyboard &&
        ShortcutPressed("delete_selection")) {
        DeleteSelection();
    }
    // フォーカスはViewportかHierarchyにフォーカスがあるときだけ効く（従来どおり）。
    if (!m_selectedIds.empty() && (m_viewportHovered || m_hierarchyFocused) &&
        ShortcutPressed("frame_selected")) {
        FocusSelected();
    }
    // カメラブックマークのスロット（割り当て表経由、既定はCtrl+数字で保存・数字で呼び出し）。
    // フォーカスと同じ条件で、ViewportかHierarchyにフォーカスがあるときだけ効く。
    if (m_viewportHovered || m_hierarchyFocused) {
        for (int slot = 1; slot <= 9; ++slot) {
            char saveId[32];
            char recallId[32];
            std::snprintf(saveId, sizeof(saveId), "bookmark_save_%d", slot);
            std::snprintf(recallId, sizeof(recallId), "bookmark_recall_%d", slot);
            if (ShortcutPressed(saveId)) {
                SaveBookmarkSlot(slot);
            }
            if (ShortcutPressed(recallId)) {
                RecallBookmarkSlot(slot);
            }
        }
    }
    // 軸方向ビュー（割り当て表経由、既定はテンキー）。2D表示中は無効。
    // フォーカス条件はブックマークと同じ（ViewportかHierarchy）。
    if (!m_viewport2D && (m_viewportHovered || m_hierarchyFocused)) {
        if (ShortcutPressed("view_front")) GoToAxisView(AxisView::Front);
        if (ShortcutPressed("view_back")) GoToAxisView(AxisView::Back);
        if (ShortcutPressed("view_right")) GoToAxisView(AxisView::Right);
        if (ShortcutPressed("view_left")) GoToAxisView(AxisView::Left);
        if (ShortcutPressed("view_top")) GoToAxisView(AxisView::Top);
        if (ShortcutPressed("view_bottom")) GoToAxisView(AxisView::Bottom);
        if (ShortcutPressed("view_toggle_projection")) ToggleEditorProjection();
    }
}

void EditorScene::EnsureMaterialEditCallbacks() {
    if (m_materialEditReady) {
        return;
    }
    m_materialEditReady = true;
    m_materialEdit.readFile = [this](const std::string& path, std::string& text) {
        std::filesystem::path fullPath;
        std::string normalized;
        if (!TryResolveProjectPath(std::filesystem::path(GetProjectDirectory()), path,
                                   fullPath, normalized)) {
            return false;
        }
        return ReadTextFile(fullPath.wstring(), text);
    };
    m_materialEdit.writeFile = [this](const std::string& path, const std::string& text) {
        std::filesystem::path fullPath;
        std::string normalized;
        if (!TryResolveProjectPath(std::filesystem::path(GetProjectDirectory()), path,
                                   fullPath, normalized)) {
            return false;
        }
        return WriteTextFile(fullPath.wstring(), text);
    };
}

bool EditorScene::EnsureMaterialTracked(const std::string& path,
                                        Engine::MaterialData& outCurrent) {
    EnsureMaterialEditCallbacks();
    Engine::MaterialData baseline;
    bool isNewTracking = false;
    if (!m_materialEdit.BeginTracking(path, outCurrent, baseline, isNewTracking)) {
        return false;
    }
    if (isNewTracking) {
        // 編集前の内容を基準として全履歴スナップショットへ挿入する
        // （どの時点へ戻っても編集前の内容へ復元できるようにする）。
        m_undoHistory.TransformAuxiliary([&path, &baseline](std::string& auxiliary) {
            auxiliary = MaterialEditSession::InsertBaseline(auxiliary, path, baseline);
        });
    }
    return true;
}

bool EditorScene::CommitMaterialPreview() {
    if (!m_materialEdit.HasPreview()) {
        return true;
    }
    const std::string path = m_materialEdit.PreviewPath();
    const bool committed = m_materialEdit.CommitPreview();
    m_sceneRenderer.ClearMaterialPreview(path);
    if (!committed) {
        Core::LogError("Editor: material save failed: " + path);
    }
    return committed;
}

bool EditorScene::ApplyMaterialAuxiliary(const std::string& auxiliary) {
    EnsureMaterialEditCallbacks();
    if (m_materialEdit.HasPreview()) {
        m_sceneRenderer.ClearMaterialPreview(m_materialEdit.PreviewPath());
    }
    if (!m_materialEdit.ApplyAuxiliaryJson(auxiliary)) {
        return false;
    }
    // 書き戻したファイルを描画側へ即時反映させる。
    for (const std::string& path : m_materialEdit.TrackedPaths()) {
        m_sceneRenderer.ForgetAsset(path);
    }
    return true;
}

void EditorScene::Undo() {
    if (m_playing) {
        return;
    }
    const std::string* target = m_undoHistory.UndoTarget();
    const std::string* auxiliaryTarget = m_undoHistory.UndoTargetAuxiliary();
    if (!target || !auxiliaryTarget) {
        return;
    }
    const std::string current = m_scene.Serialize();
    const std::string currentAuxiliary = CurrentMaterialAuxiliary();
    const std::string json = *target;
    const std::string auxiliary = *auxiliaryTarget;
    // マテリアルファイルの書き戻しに失敗したらUndo自体を中止する
    // （シーンだけ戻ってマテリアルが食い違う状態を避ける）。
    if (!ApplyMaterialAuxiliary(auxiliary)) {
        Core::LogWarning("Editor: undo failed (material could not be restored)");
        return;
    }
    if (m_scene.Deserialize(json)) {
        m_undoHistory.ConfirmUndo(current, currentAuxiliary);
        // 対象が差し替わったため、ギズモの開始状態を取り直す
        // （古い開始行列のまま適用するとUndoが打ち消される）。
        m_gizmoDragging = false;
        m_multiDragSession.End();
        PruneSelection();
        Core::LogInfo("Editor: undo");
    } else {
        ApplyMaterialAuxiliary(currentAuxiliary); // マテリアルを元へ戻す
        Core::LogWarning("Editor: undo failed (history entry could not be applied)");
    }
}

void EditorScene::Redo() {
    if (m_playing) {
        return;
    }
    const std::string* target = m_undoHistory.RedoTarget();
    const std::string* auxiliaryTarget = m_undoHistory.RedoTargetAuxiliary();
    if (!target || !auxiliaryTarget) {
        return;
    }
    const std::string current = m_scene.Serialize();
    const std::string currentAuxiliary = CurrentMaterialAuxiliary();
    const std::string json = *target;
    const std::string auxiliary = *auxiliaryTarget;
    if (!ApplyMaterialAuxiliary(auxiliary)) {
        Core::LogWarning("Editor: redo failed (material could not be restored)");
        return;
    }
    if (m_scene.Deserialize(json)) {
        m_undoHistory.ConfirmRedo(current, currentAuxiliary);
        m_gizmoDragging = false;
        m_multiDragSession.End();
        PruneSelection();
        Core::LogInfo("Editor: redo");
    } else {
        ApplyMaterialAuxiliary(currentAuxiliary);
        Core::LogWarning("Editor: redo failed (history entry could not be applied)");
    }
}

void EditorScene::JumpUndoHistory(int delta) {
    if (m_playing || delta == 0) {
        return;
    }
    const std::string* target = m_undoHistory.JumpTarget(delta);
    const std::string* auxiliaryTarget = m_undoHistory.JumpTargetAuxiliary(delta);
    if (!target || !auxiliaryTarget) {
        return;
    }
    const std::string current = m_scene.Serialize();
    const std::string currentAuxiliary = CurrentMaterialAuxiliary();
    const std::string json = *target;
    const std::string auxiliary = *auxiliaryTarget;
    if (!ApplyMaterialAuxiliary(auxiliary)) {
        Core::LogWarning("Editor: undo history jump failed (material could not be restored)");
        return;
    }
    if (m_scene.Deserialize(json)) {
        m_undoHistory.ConfirmJump(delta, current, currentAuxiliary);
        // Undo/Redoと同じく、対象が差し替わったためギズモの開始状態を取り直す。
        m_gizmoDragging = false;
        m_multiDragSession.End();
        PruneSelection();
        Core::LogInfo("Editor: undo history jump (" + std::to_string(delta) + ")");
    } else {
        ApplyMaterialAuxiliary(currentAuxiliary);
        Core::LogWarning("Editor: undo history jump failed (entry could not be applied)");
    }
}

bool EditorScene::IsDragInteractionActive() const {
    return ImGui::IsAnyItemActive() || ImGuizmo::IsUsingAny() || m_uiDragActive;
}

void EditorScene::CommitUndoIfChanged() {
    // ドラッグ中（Inspectorの数値ドラッグ、ギズモ操作、文字入力）は確定を待つ。
    // 離した時点で1回だけ履歴に積むことで、1操作=1Undoになる
    // （集約規則はUndoHistory::CommitIfChanged。操作中はシリアライズも省く）。
    if (m_playing || IsDragInteractionActive()) {
        return;
    }
    // マテリアルの編集中プレビューは、操作が終わった時点でファイルへ
    // 保存して確定する（シーン保存を待たない）。
    CommitMaterialPreview();
    const std::string currentJson = m_scene.Serialize();
    const std::string auxiliary = CurrentMaterialAuxiliary();
    if (currentJson == m_undoHistory.LastCommitted() &&
        auxiliary == m_undoHistory.LastCommittedAuxiliary()) {
        return;
    }
    // 履歴パネル用の操作名は、直前の確定状態との差分から決める。
    // シーンが変わらずマテリアルだけ変わった場合は専用の名前を使う。
    const std::string label =
        currentJson == m_undoHistory.LastCommitted()
            ? "マテリアル編集"
            : DeriveUndoLabel(m_undoHistory.LastCommitted(), currentJson);
    m_undoHistory.CommitIfChanged(false, false, currentJson, label, auxiliary);
}

void EditorScene::ResetUndoHistory() {
    // シーン切り替えではマテリアルの編集セッションも初期化する
    // （描画側の編集中プレビューも外す）。
    if (m_materialEdit.HasPreview()) {
        m_sceneRenderer.ClearMaterialPreview(m_materialEdit.PreviewPath());
    }
    m_materialEdit.Reset();
    m_undoHistory.Reset(m_scene.Serialize(), CurrentMaterialAuxiliary());
    m_multiDragSession.End();
    // シーンが切り替わったらHierarchyの検索と開閉状態も初期化する
    // （Inspectorの欄の開閉は種別ごとの好みとして維持する）。
    m_hierarchySearchBuffer[0] = '\0';
    m_hierarchyFilters.Clear();
    m_hierarchyFilterActive = false;
    m_hierarchyOpenIds.clear();
}

void EditorScene::DuplicateSelected() {
    if (m_playing || m_selectedIds.empty()) {
        return;
    }
    // 親子同時選択では子は親の複製で一緒に増えるため、ルートだけを複製する。
    std::vector<std::uint32_t> newIds;
    for (std::uint32_t id : SelectionRoots()) {
        const std::uint32_t newId = m_scene.DuplicateEntity(id);
        if (newId != 0) {
            newIds.push_back(newId);
        }
    }
    if (!newIds.empty()) {
        m_selectedIds = newIds;
        m_selectionAnchorId = newIds.back();
        Core::LogInfo("Editor: entity duplicated");
    }
}

void EditorScene::Update(float deltaTime) {
    // 固定タイムステップ側はシミュレーション専用。入力処理は FrameUpdate に置く。
    if (m_playing) {
        // スクリプト（入力→速度設定など）→ 物理 → 衝突通知、の順で進める。
        m_scriptSystem.Update(m_scene, deltaTime, m_engine->GetInput());
        m_scene.Update(deltaTime);
        m_scriptSystem.DispatchCollisions(m_scene);
        // スクリプトからのシーン遷移要求があれば、ステップの終わりに差し替える。
        std::string loadPath;
        if (m_scriptSystem.ConsumeSceneLoadRequest(loadPath)) {
            LoadSceneForPlay(loadPath);
            // 遷移を消費したフレームは残りステップを実行しない
            // （遷移先シーンが同フレームで進まないように）。
            m_engine->StopRemainingStepsThisFrame();
        }
    }
}

void EditorScene::LoadSceneForPlay(const std::string& relativePath) {
    namespace fs = std::filesystem;
    const std::string target = relativePath.empty() ? m_playScenePath : relativePath;
    if (target.empty()) {
        Core::LogError("Scene load failed: no scene path (save the scene first)");
        return;
    }
    const fs::path sceneFile =
        fs::path(GetProjectDirectory()) /
        fs::path(std::u8string(target.begin(), target.end()));
    std::string text;
    if (!ReadTextFile(sceneFile.wstring(), text)) {
        Core::LogError("Scene load failed: file not found: " + target);
        return;
    }
    m_scriptSystem.Stop();
    m_engine->GetAudio().StopAll();
    // 前シーンの入力（遷移のきっかけになったキー押下やマウス移動量）が
    // 新シーンの Start / 最初のステップへ混入しないよう破棄する。
    m_engine->GetInput().ClearStepState();
    if (!m_scene.Deserialize(text)) {
        // Deserialize は失敗時に元のシーンを保つため、スクリプトだけ再開する。
        Core::LogError("Scene load failed: invalid scene file: " + target);
        m_particleSystem.StartScene(m_scene);
        m_animationSystem.StartScene(m_scene);
        m_engine->GetAudio().PlaySceneSources(m_scene);
        if (m_paused) {
            m_engine->GetAudio().PauseAll(); // 一時停止中は遷移先の音も止めておく
        }
        m_scriptSystem.Start(m_scene, &m_engine->GetInput());
        return;
    }
    m_playScenePath = target;
    ClearSelection();
    m_screenUi.Reset();
    m_engine->GetInput().SetUiMouseConsumed(false);
    m_gameDragCaptured = false; // 遷移前のドラッグ状態を新シーンへ持ち越さない
    m_sceneDragActive = false;
    // スクリプトのStart()より先にシステム側を開始する（Play開始時と同じ順序）。
    m_particleSystem.StartScene(m_scene);
    m_animationSystem.StartScene(m_scene);
    m_engine->GetAudio().PlaySceneSources(m_scene);
    if (m_paused) {
        m_engine->GetAudio().PauseAll(); // 一時停止中は遷移先の音も止めておく
    }
    m_scriptSystem.Start(m_scene, &m_engine->GetInput());
    Core::LogInfo("Editor: scene loaded for play: " + target);
}

void EditorScene::NewScene() {
    m_scene.Clear();
    m_particleSystem.Reset(); // 前のシーンの粒子状態を持ち越さない。
    m_animationSystem.Reset();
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

    ClearSelection();
    m_scenePath.clear();
    m_savedJson = m_scene.Serialize();
    // 現在のシーンが変わったため、参照先表示の走査キャッシュを作り直す。
    m_assetRefCacheValid = false;
    ResetUndoHistory();
    ResetAutosaveState();
    RefreshAssetBaseDirectory();
    RefreshCameraBookmarkScene();
    Core::LogInfo("Editor: new scene created");
}

void EditorScene::OpenScene() {
    const std::wstring path =
        ShowFileDialog(m_engine->GetWindow().GetHandle(), false, DialogKind::Scene, L"");
    if (path.empty()) {
        return;
    }
    OpenSceneFile(path);
}

void EditorScene::OpenSceneFile(const std::wstring& path) {
    std::string text;
    if (!ReadTextFile(path, text) || !m_scene.Deserialize(text)) {
        // 開けなかった場合は参照ジャンプの保留も捨てる。
        m_pendingRefSelect = false;
        ShowResult("Open Failed", "Could not load the scene file.");
        return;
    }
    m_scenePath = path;
    m_savedJson = m_scene.Serialize();
    ClearSelection();
    // 参照ジャンプで開いた場合は、対象エンティティを選択する。
    ApplyPendingReferenceSelection(path);
    // 現在のシーンが変わったため、参照先表示の走査キャッシュを作り直す。
    m_assetRefCacheValid = false;
    m_particleSystem.Reset(); // 前のシーンの粒子状態を持ち越さない。
    m_animationSystem.Reset();
    ResetUndoHistory();
    ResetAutosaveState();
    RefreshAssetBaseDirectory();
    RefreshCameraBookmarkScene();
    Core::LogInfo("Editor: scene loaded");
    // 開くことに成功したシーンを最近使った一覧へ記録する
    // （ダイアログ・Projectパネル・参照ジャンプ・最近使った一覧の共通経路）。
    RecordRecentScene(path);
    // このシーンの復旧が未決定なら、復旧ダイアログを出し直す。
    // 相対パスが空の場合（プロジェクト外のシーン）は未保存シーン分の
    // 候補と誤って一致させない。
    const std::string relative = CurrentSceneRelativePath();
    if (!relative.empty() && HasRecoveryCandidateForScene(m_recoveryCandidates, relative)) {
        m_recoveryPopupRequested = true;
    }
}

void EditorScene::NewProject() {
    namespace fs = std::filesystem;
    const std::wstring folder =
        ShowFileDialog(m_engine->GetWindow().GetHandle(), false, DialogKind::Folder, L"");
    if (folder.empty()) {
        return;
    }
    const fs::path projectDir(folder);
    std::error_code error;
    fs::create_directories(projectDir / L"scenes", error);
    fs::create_directories(projectDir / L"assets", error);

    Engine::ProjectSettings settings;
    settings.name = WideToUtf8(projectDir.filename().wstring());
    if (settings.name.empty()) {
        settings.name = "MyGame";
    }
    const fs::path projectFile = projectDir / L"project.json";
    if (!Engine::SaveProjectSettings(projectFile, settings)) {
        ShowResult("New Project Failed", "Could not write project.json.");
        return;
    }
    m_projectPath = projectFile.wstring();
    m_projectSettings = settings;
    m_engine->GetGraphics().SetMsaaSamples(settings.msaaSamples);
    // 新しいプロジェクトに前プロジェクトの復旧候補を持ち越さない。
    m_recoveryCandidates.clear();
    m_assetGridFolder = "assets"; // グリッド表示は assets ルートから始める

    // 開始シーンとして既定シーンを作って保存する。
    NewScene();
    const fs::path mainScene = projectDir / L"scenes" / L"main.json";
    if (!WriteTextFile(mainScene.wstring(), m_scene.Serialize())) {
        ShowResult("New Project Failed", "Could not write the start scene.");
        return;
    }
    m_scenePath = mainScene.wstring();
    m_savedJson = m_scene.Serialize();
    RefreshAssetBaseDirectory();
    RefreshCameraBookmarkScene();
    Core::LogInfo("Editor: project created");
    // 作成したプロジェクトと開始シーンを最近使った一覧へ記録する。
    RecordRecentProject(m_projectPath, settings.name);
    RecordRecentScene(mainScene.wstring());
    ShowResult("Project Created",
               "The project was created with scenes/main.json as the start scene.\n"
               "Add scenes under scenes/ and assets under assets/.");
}

void EditorScene::OpenProject() {
    const std::wstring path =
        ShowFileDialog(m_engine->GetWindow().GetHandle(), false, DialogKind::Project, L"");
    if (path.empty()) {
        return;
    }
    OpenProjectFile(path);
}

void EditorScene::OpenProjectFile(const std::wstring& path) {
    namespace fs = std::filesystem;
    if (!m_projectPath.empty() && IsSameRecentPath(WideToUtf8(path), WideToUtf8(m_projectPath))) {
        return; // 現在のプロジェクトを開き直しても何もしない
    }
    Engine::ProjectSettings settings;
    if (!Engine::LoadProjectSettings(fs::path(path), settings)) {
        ShowResult("Open Project Failed", "Could not load project.json.");
        return;
    }
    m_projectPath = path;
    m_projectSettings = settings;
    m_engine->GetGraphics().SetMsaaSamples(settings.msaaSamples);
    // 前プロジェクトの復旧候補を開始シーンの判定へ持ち越さない
    // （走査は開始シーンを開いた後に行うため、先に消しておく）。
    m_recoveryCandidates.clear();
    m_recoveryPopupRequested = false;
    m_assetGridFolder = "assets"; // グリッド表示は assets ルートから始める
    RefreshAssetBaseDirectory();
    Core::LogInfo("Editor: project opened");
    // 開くことに成功したプロジェクトを最近使った一覧へ記録する
    // （開始シーンが開けなくてもプロジェクト自体は開けている）。
    RecordRecentProject(path, settings.name);

    const fs::path startScene =
        fs::path(GetProjectDirectory()) /
        fs::path(std::u8string(settings.startScene.begin(), settings.startScene.end()));
    if (fs::exists(startScene)) {
        OpenSceneFile(startScene.wstring());
    } else {
        NewScene();
        Core::LogError("Editor: start scene not found: " + settings.startScene);
    }
    // 前回の異常終了で残った復旧ファイルがあれば復旧を提案する。
    ScanForRecovery();
}

void EditorScene::RecordRecentScene(const std::wstring& path) {
    if (path.empty()) {
        return;
    }
    const std::string pathUtf8 = WideToUtf8(path);
    // 記録は保存まで含めて失敗してもログのみに留める（開く操作を妨げない）。
    if (AddRecentItem(m_recentItems.scenes, pathUtf8, RecentPathFileName(pathUtf8),
                      RecentNowUnixSeconds(), kMaxRecentScenes)) {
        SaveEditorSettings();
    }
}

void EditorScene::RecordRecentProject(const std::wstring& path, const std::string& name) {
    if (path.empty()) {
        return;
    }
    if (AddRecentItem(m_recentItems.projects, WideToUtf8(path), name, RecentNowUnixSeconds(),
                      kMaxRecentProjects)) {
        SaveEditorSettings();
    }
}

void EditorScene::DrawRecentScenesMenu() {
    const RecentMenuRequest request = DrawRecentItemsMenu(
        "Recent Scenes", m_recentItems.scenes, /*projectMode=*/false, WideToUtf8(m_scenePath),
        RecentFileExistsUtf8);
    switch (request.kind) {
    case RecentMenuRequest::Kind::Open:
        if (request.index < m_recentItems.scenes.size()) {
            // 未保存変更の確認を経て開く（既存の開く経路と同じ扱い）。
            RequestAction(PendingAction::OpenSceneFile,
                          Utf8ToWide(m_recentItems.scenes[request.index].path));
        }
        break;
    case RecentMenuRequest::Kind::RemoveMissing:
        if (RemoveMissingRecentItems(m_recentItems.scenes, RecentFileExistsUtf8) > 0) {
            SaveEditorSettings();
        }
        break;
    case RecentMenuRequest::Kind::Clear:
        m_recentItems.scenes.clear();
        SaveEditorSettings();
        break;
    case RecentMenuRequest::Kind::None:
        break;
    }
}

void EditorScene::DrawRecentProjectsMenu() {
    const RecentMenuRequest request = DrawRecentItemsMenu(
        "Recent Projects", m_recentItems.projects, /*projectMode=*/true,
        WideToUtf8(m_projectPath), RecentFileExistsUtf8);
    switch (request.kind) {
    case RecentMenuRequest::Kind::Open:
        if (request.index < m_recentItems.projects.size()) {
            // 未保存変更の確認を経てプロジェクトを切り替える。
            RequestAction(PendingAction::OpenProjectFile,
                          Utf8ToWide(m_recentItems.projects[request.index].path));
        }
        break;
    case RecentMenuRequest::Kind::RemoveMissing:
        if (RemoveMissingRecentItems(m_recentItems.projects, RecentFileExistsUtf8) > 0) {
            SaveEditorSettings();
        }
        break;
    case RecentMenuRequest::Kind::Clear:
        m_recentItems.projects.clear();
        SaveEditorSettings();
        break;
    case RecentMenuRequest::Kind::None:
        break;
    }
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
    // 通常保存が成功したら復旧ファイルは不要になる。
    // 別名保存では旧保存先の復旧ファイルも消す。未保存シーン分の復旧ファイルは、
    // このシーン自体が未保存だった場合だけ消す（別の未保存シーン分を消さない）。
    // 別名保存で別のシーンファイルへ上書きした場合、そのシーンの未決定の
    // 復旧ファイルは消さない（PlanAutosaveDeletionOnSave）。
    const bool wasUntitled = m_scenePath.empty();
    const std::string oldSceneRelative = CurrentSceneRelativePath();
    m_scenePath = path;
    m_savedJson = text;
    const AutosaveSaveDeletionPlan deletionPlan = PlanAutosaveDeletionOnSave(
        wasUntitled, oldSceneRelative, CurrentSceneRelativePath());
    if (deletionPlan.deleteUntitled) {
        DeleteAutosaveFile("");
    }
    if (deletionPlan.deleteOld) {
        DeleteAutosaveFile(oldSceneRelative);
    }
    if (deletionPlan.deleteNew) {
        DeleteAutosaveFile(CurrentSceneRelativePath());
    }
    m_lastAutosavedJson.clear();
    m_autosaveStatusText.clear();
    RefreshAssetBaseDirectory();
    // 別名保存ではシーンが複製されるため、ブックマークも新しい保存先へ複製する。
    const std::string newBookmarkKey = CurrentBookmarkSceneKey();
    if (newBookmarkKey != m_bookmarkSceneKey && !m_bookmarkSceneKey.empty()) {
        const auto it = m_cameraBookmarks.find(m_bookmarkSceneKey);
        if (it != m_cameraBookmarks.end() &&
            m_cameraBookmarks.find(newBookmarkKey) == m_cameraBookmarks.end()) {
            m_cameraBookmarks[newBookmarkKey] = it->second;
            SaveCameraBookmarks();
        }
    }
    RefreshCameraBookmarkScene(); // 保存先が決まったらブックマークのキーを合わせる
    // 保存したシーンの内容が変わったため、参照先表示の走査キャッシュを作り直す。
    m_assetRefCacheValid = false;
    Core::LogInfo("Editor: scene saved");
    // 保存先が決まったシーンを最近使った一覧へ記録する
    // （新規シーンの初回保存や別名保存でも一覧から開けるようにする）。
    RecordRecentScene(path);
}

std::string EditorScene::CurrentSceneRelativePath() const {
    if (m_projectPath.empty() || m_scenePath.empty()) {
        return {};
    }
    std::string relativeUtf8;
    if (TryMakeProjectRelativePath(std::filesystem::path(m_scenePath),
                                   std::filesystem::path(GetProjectDirectory()),
                                   relativeUtf8)) {
        return relativeUtf8;
    }
    return {}; // プロジェクト外のシーンは自動保存の対象外
}

void EditorScene::ResetAutosaveState() {
    m_autosaveTimerSeconds = 0.0;
    m_lastAutosavedJson.clear();
    m_autosaveStatusText.clear();
}

void EditorScene::UpdateAutosave(float deltaTime) {
    m_autosaveTimerSeconds += static_cast<double>(deltaTime);
    // 操作が落ち着いているか（ウィジェット操作中・ギズモドラッグ中・
    // ドラッグ＆ドロップ中は書かない。テキスト入力中も操作中に含まれる）。
    const bool settled = !ImGui::IsAnyItemActive() && !m_gizmoDragging &&
                         ImGui::GetDragDropPayload() == nullptr;
    // 復旧が未決定のシーンでは、復旧ファイルを上書きしない。
    const std::string relative = CurrentSceneRelativePath();
    const bool blockedByRecovery =
        HasRecoveryCandidateForScene(m_recoveryCandidates, relative);
    AutosaveGateInput gate;
    gate.enabled = m_projectSettings.autosaveEnabled;
    gate.hasProject = !m_projectPath.empty();
    gate.playing = m_playing;
    gate.dirty = IsSceneDirty();
    gate.settled = settled;
    gate.blockedByRecovery = blockedByRecovery;
    gate.timerSeconds = m_autosaveTimerSeconds;
    gate.intervalMinutes = m_projectSettings.autosaveIntervalMinutes;
    // 内容の変化は書き出し判定の最後に見る（Serialize の回数を抑える）。
    gate.contentChanged = true;
    const AutosaveDecision decision = DecideAutosave(gate);
    if (decision == AutosaveDecision::SkipNoChange) {
        m_autosaveTimerSeconds = 0.0;
        return;
    }
    if (decision == AutosaveDecision::Write) {
        // 書き込みに失敗した場合は全間隔を待たずに再試行する。
        const AutosaveWriteResult result = WriteAutosaveJson(m_scene.Serialize());
        m_autosaveTimerSeconds =
            AutosaveTimerAfterWrite(result, m_projectSettings.autosaveIntervalMinutes);
    }
    // Wait の場合はタイマーを保持し、次フレームで再判定する。
}

bool EditorScene::WriteAutosaveNow() {
    if (m_playing) {
        return false;
    }
    return WriteAutosaveJson(m_scene.Serialize()) == AutosaveWriteResult::Written;
}

AutosaveWriteResult EditorScene::WriteAutosaveJson(const std::string& json) {
    namespace fs = std::filesystem;
    if (m_projectPath.empty() || !m_projectSettings.autosaveEnabled) {
        return AutosaveWriteResult::Blocked;
    }
    if (json == m_lastAutosavedJson) {
        return AutosaveWriteResult::Unchanged; // 前回の自動保存から変わっていない
    }
    const std::string relative = CurrentSceneRelativePath();
    // 保存済みシーンがプロジェクト外にある場合は対象外（相対パスが取れない）。
    if (!m_scenePath.empty() && relative.empty()) {
        return AutosaveWriteResult::Blocked;
    }
    // 復旧が未決定のシーンでは、復旧ファイルを上書きしない。
    if (HasRecoveryCandidateForScene(m_recoveryCandidates, relative)) {
        return AutosaveWriteResult::Blocked;
    }
    AutosaveMeta meta;
    meta.scenePath = relative;
    meta.sceneName = m_scene.name;
    // Play中のスナップショットを書く場合に備え、シーン名は書き出すJSON側から取る。
    {
        const nlohmann::json parsed = nlohmann::json::parse(json, nullptr, false);
        if (parsed.is_object()) {
            const auto nameIt = parsed.find("name");
            if (nameIt != parsed.end() && nameIt->is_string()) {
                meta.sceneName = nameIt->get<std::string>();
            }
        }
    }
    meta.savedAtUnix = NowUnixSeconds();
    meta.sourceModifiedUnix =
        m_scenePath.empty() ? 0 : FileModifiedUnixSeconds(fs::path(m_scenePath));
    const std::string text = SerializeAutosaveFile(meta, json);
    if (text.empty()) {
        return AutosaveWriteResult::Failed;
    }
    const fs::path filePath = AutosaveFilePathFor(fs::path(GetProjectDirectory()), relative);
    std::error_code error;
    fs::create_directories(filePath.parent_path(), error);
    if (!WriteTextFile(filePath.wstring(), text)) {
        Core::LogWarning("Editor: could not write autosave file");
        return AutosaveWriteResult::Failed;
    }
    m_lastAutosavedJson = json;
    m_autosaveStatusText = "Autosaved " + FormatUnixClockTime(meta.savedAtUnix);
    Core::LogInfo("Editor: scene autosaved");
    return AutosaveWriteResult::Written;
}

void EditorScene::DeleteAutosaveFile(const std::string& sceneRelativePath) {
    namespace fs = std::filesystem;
    if (m_projectPath.empty()) {
        return;
    }
    const fs::path projectDir(GetProjectDirectory());
    const fs::path filePath = AutosaveFilePathFor(projectDir, sceneRelativePath);
    std::error_code error;
    fs::remove(filePath, error);
    // 旧形式の復旧ファイルも片付ける。ただし未保存シーン分の保存先と
    // 同じ場所になる場合は、別のシーンの復旧ファイルを消さない。
    const fs::path legacyPath = LegacyAutosaveFilePathFor(projectDir, sceneRelativePath);
    if (legacyPath != filePath &&
        (sceneRelativePath.empty() || legacyPath != AutosaveFilePathFor(projectDir, ""))) {
        fs::remove(legacyPath, error);
    }
    // 消したファイルを指す候補が残ると自動保存が塞がれ続けるため、
    // 対応する候補も取り除く。
    RemoveRecoveryCandidatesForScene(m_recoveryCandidates, sceneRelativePath);
}

void EditorScene::DeleteCurrentSceneAutosave() {
    // プロジェクト外のシーンには復旧ファイルが無いため何もしない
    // （相対パスが空でも未保存シーン分を消さない）。
    if (!m_scenePath.empty() && CurrentSceneRelativePath().empty()) {
        return;
    }
    // 復旧が未決定のシーンでは、決定前に復旧ファイルを消さない
    // （正常終了や変更破棄で未決定の復旧データを失わないため。
    // 通常保存は DeleteAutosaveFile を直接呼んで候補ごと片付ける）。
    if (HasRecoveryCandidateForScene(m_recoveryCandidates, CurrentSceneRelativePath())) {
        return;
    }
    DeleteAutosaveFile(CurrentSceneRelativePath());
}

void EditorScene::ScanForRecovery() {
    namespace fs = std::filesystem;
    m_recoveryCandidates.clear();
    if (m_projectPath.empty()) {
        return;
    }
    const fs::path autosaveDir = fs::path(GetProjectDirectory()) / L".mudx" / L"autosave";
    std::error_code error;
    // 読み取れないフォルダがあっても例外にせず列挙する（ListAutosaveFiles）。
    for (const fs::path& autosaveFile : ListAutosaveFiles(autosaveDir)) {
        const std::string fileName = WideToUtf8(autosaveFile.filename().generic_wstring());
        std::string text;
        if (!ReadTextFile(autosaveFile.wstring(), text)) {
            // 一時的に読めないだけかもしれないため、ファイルは消さない。
            Core::LogWarning("Editor: could not read autosave file: " + fileName);
            continue;
        }
        AutosaveMeta meta;
        std::string sceneJson;
        const bool parseOk = ParseAutosaveFile(text, meta, sceneJson);
        // シーンとして読めるかも確認する（読めない復旧ファイルは提案しない）。
        Engine::Scene probe;
        const bool sceneParseOk = parseOk && probe.Deserialize(sceneJson);
        // 元シーンの内容と新旧を調べる。
        bool sourceExists = false;
        bool sourceNewer = false;
        std::string sourceText;
        if (!meta.scenePath.empty()) {
            std::filesystem::path sourcePath;
            std::string normalized;
            if (TryResolveProjectPath(fs::path(GetProjectDirectory()), meta.scenePath,
                                      sourcePath, normalized) &&
                fs::exists(sourcePath, error)) {
                sourceExists = true;
                ReadTextFile(sourcePath.wstring(), sourceText);
                sourceNewer =
                    FileModifiedUnixSeconds(sourcePath) > meta.savedAtUnix;
            }
        }
        const RecoveryDecision decision =
            DecideRecovery(parseOk, sceneParseOk, sourceExists, sceneJson, sourceText);
        if (decision == RecoveryDecision::SkipInvalid) {
            // 壊れたファイルや将来の形式は消さずに無視する
            // （次回の自動保存で上書きされるまで残る）。
            Core::LogWarning("Editor: ignoring invalid autosave file: " + fileName);
            continue;
        }
        if (ShouldDeleteRecoveryFile(decision)) {
            // 元シーンと同じ内容なら復旧は不要（古い残骸として消す）。
            fs::remove(autosaveFile, error);
            continue;
        }
        RecoveryCandidate candidate;
        candidate.meta = meta;
        candidate.autosaveFile = autosaveFile;
        candidate.sceneJson = sceneJson;
        candidate.sourceExists = sourceExists;
        candidate.sourceNewer = sourceNewer;
        m_recoveryCandidates.push_back(std::move(candidate));
    }
    // 同じシーンの候補が複数ある場合は最も新しいものだけを残す。
    std::vector<fs::path> removedFiles;
    m_recoveryCandidates =
        SelectNewestRecoveryCandidates(m_recoveryCandidates, removedFiles);
    for (const fs::path& removedFile : removedFiles) {
        fs::remove(removedFile, error);
    }
    if (!m_recoveryCandidates.empty()) {
        m_recoveryPopupRequested = true;
        Core::LogInfo("Editor: scene recovery data found");
    }
}

void EditorScene::DrawRecoveryPopup() {
    if (m_recoveryPopupRequested) {
        ImGui::OpenPopup("SceneRecovery");
        m_recoveryPopupRequested = false;
    }
    if (m_recoveryCandidates.empty()) {
        return;
    }
    // 現在のシーンに未保存変更がある間とPlay中は復旧できない
    // （IsSceneDirty はPlay中は常に false のため、Play中も明示的に除く）。
    const RecoveryActionResult result =
        DrawSceneRecoveryPopup(m_recoveryCandidates, !m_playing && !IsSceneDirty());
    switch (result.action) {
    case RecoveryAction::Recover:
        if (result.index >= 0) {
            RecoverCandidate(static_cast<std::size_t>(result.index));
        }
        break;
    case RecoveryAction::Discard:
        if (result.index >= 0) {
            DiscardCandidate(static_cast<std::size_t>(result.index));
        }
        break;
    case RecoveryAction::DiscardAll:
        while (!m_recoveryCandidates.empty()) {
            DiscardCandidate(0);
        }
        break;
    case RecoveryAction::KeepLater:
    case RecoveryAction::None:
        break;
    }
}

void EditorScene::RecoverCandidate(std::size_t index) {
    namespace fs = std::filesystem;
    if (index >= m_recoveryCandidates.size() || m_playing || IsSceneDirty()) {
        return;
    }
    const RecoveryCandidate candidate = m_recoveryCandidates[index];
    // まず一時シーンで読めることを確かめてから現在のシーンへ反映する。
    Engine::Scene probe;
    if (!probe.Deserialize(candidate.sceneJson)) {
        Core::LogWarning("Editor: autosave scene could not be loaded, discarding it");
        DiscardCandidate(index);
        return;
    }
    if (!m_scene.Deserialize(candidate.sceneJson)) {
        Core::LogWarning("Editor: autosave scene could not be loaded, discarding it");
        DiscardCandidate(index);
        return;
    }
    // 保存先は元シーン（未保存シーンの復旧では保存先なしのまま）。
    m_scenePath.clear();
    if (!candidate.meta.scenePath.empty()) {
        std::filesystem::path sourcePath;
        std::string normalized;
        if (TryResolveProjectPath(fs::path(GetProjectDirectory()),
                                  candidate.meta.scenePath, sourcePath, normalized)) {
            m_scenePath = sourcePath.wstring();
        }
    }
    // 未保存判定の基準は元シーンの内容（復旧内容と違えば未保存になる）。
    // 元シーンが無い場合は空を基準にして未保存として扱う。
    m_savedJson.clear();
    if (!m_scenePath.empty()) {
        std::string sourceText;
        Engine::Scene sourceScene;
        if (ReadTextFile(m_scenePath, sourceText) && sourceScene.Deserialize(sourceText)) {
            m_savedJson = sourceScene.Serialize();
        }
    }
    ClearSelection();
    m_particleSystem.Reset();
    m_animationSystem.Reset();
    ResetUndoHistory();
    ResetAutosaveState();
    // 復旧直後の内容は復旧ファイルと同一のため、次回の自動保存で書き直さない。
    m_lastAutosavedJson = m_scene.Serialize();
    m_autosaveStatusText =
        "Autosaved " + FormatUnixClockTime(candidate.meta.savedAtUnix);
    RefreshAssetBaseDirectory();
    RefreshCameraBookmarkScene();
    // 復旧ファイルは通常保存が成功するまで残す（再び落ちても復旧できる）。
    m_recoveryCandidates.erase(m_recoveryCandidates.begin() +
                               static_cast<std::ptrdiff_t>(index));
    Core::LogInfo("Editor: scene recovered from autosave");
}

void EditorScene::DiscardCandidate(std::size_t index) {
    if (index >= m_recoveryCandidates.size()) {
        return;
    }
    std::error_code error;
    std::filesystem::remove(m_recoveryCandidates[index].autosaveFile, error);
    m_recoveryCandidates.erase(m_recoveryCandidates.begin() +
                               static_cast<std::ptrdiff_t>(index));
    Core::LogInfo("Editor: autosave recovery data discarded");
}

void EditorScene::BuildGame() {
    namespace fs = std::filesystem;
    const std::wstring folder =
        ShowFileDialog(m_engine->GetWindow().GetHandle(), false, DialogKind::Folder, L"");
    if (folder.empty()) {
        return;
    }

    const std::wstring playerSource = GetExeDirectory() + L"\\MuDXPlayer.exe";
    if (!fs::exists(fs::path(playerSource))) {
        ShowResult("Build Failed",
                   "MuDXPlayer.exe was not found next to the editor.\n"
                   "Build the whole solution (MuDXPlayer project) first.");
        return;
    }

    const fs::path outputDir(folder);
    const fs::path projectDir(GetProjectDirectory());
    const bool projectMode = !m_projectPath.empty();

    // マテリアルの未確定編集を確定してから集める（ファイル内容で集めるため）。
    CommitMaterialPreview();

    // ビルド対象シーンと、参照アセット・スクリプトを集める。
    std::set<std::string> assetPaths;
    std::vector<std::string> scriptPaths;
    // クッキング用にテクスチャの用途も集める。
    std::map<std::string, std::set<Engine::TextureUsage>> textureUsages;
    const auto collectFromScene = [&assetPaths, &scriptPaths,
                                   &textureUsages](const Engine::Scene& scene) {
        CollectSceneAssetPaths(scene, assetPaths, scriptPaths);
        CollectSceneTextureUsages(scene, textureUsages);
    };

    std::vector<fs::path> sceneFiles;
    if (projectMode) {
        // 未保存の変更がある場合は、現在のシーンを保存してから集める。
        if (!m_scenePath.empty() && m_scene.Serialize() != m_savedJson) {
            SaveScene(false);
        }
        std::error_code error;
        const fs::path scenesDir = projectDir / L"scenes";
        for (const fs::directory_entry& entry : fs::directory_iterator(scenesDir, error)) {
            // .prefab.json はプレハブでありシーンではないため除外する。
            if (entry.is_regular_file() &&
                ClassifyAssetPath(WideToUtf8(entry.path().filename().generic_wstring())) ==
                    AssetKind::Scene) {
                sceneFiles.push_back(entry.path());
            }
        }
        if (sceneFiles.empty()) {
            ShowResult("Build Failed", "No scene files were found in the project's scenes folder.");
            return;
        }
        for (const fs::path& sceneFile : sceneFiles) {
            std::string text;
            Engine::Scene parsed;
            if (ReadTextFile(sceneFile.wstring(), text) && parsed.Deserialize(text)) {
                collectFromScene(parsed);
            } else {
                Core::LogError("Build: could not parse scene file: " +
                               WideToUtf8(sceneFile.filename().wstring()));
            }
        }
    } else {
        collectFromScene(m_scene);
    }

    // スクリプト内だけで参照されるアセット（Audio.Play("assets/collect.wav") 等）も集める。
    // シーンのコンポーネントに現れないため、ここで拾わないとビルド出力から漏れる。
    // 実在しない候補は後段のコピーで失敗として数えられ、結果表示に出る。
    {
        std::set<std::string> scannedScripts;
        for (const std::string& scriptPath : scriptPaths) {
            if (!scannedScripts.insert(scriptPath).second) {
                continue;
            }
            const fs::path scriptFile =
                projectDir / fs::path(std::u8string(scriptPath.begin(), scriptPath.end()));
            std::string scriptText;
            if (!ReadTextFile(scriptFile.wstring(), scriptText)) {
                continue; // 不足はコンパイル段階で失敗として扱われる
            }
            for (const std::string& candidate : ScanScriptTextForAssetPaths(scriptText)) {
                assetPaths.insert(candidate);
            }
        }
    }

    // マテリアルアセット内のテクスチャも集める（マテリアル経由の参照は
    // シーン走査だけでは漏れるため、推移的に展開する）。
    {
        std::set<std::string> expandedMaterials;
        std::vector<std::string> pending(assetPaths.begin(), assetPaths.end());
        while (!pending.empty()) {
            const std::string path = pending.back();
            pending.pop_back();
            if (ClassifyAssetPath(path) != AssetKind::Material ||
                !expandedMaterials.insert(path).second) {
                continue;
            }
            const fs::path materialFile =
                projectDir / fs::path(std::u8string(path.begin(), path.end()));
            std::string materialText;
            if (!ReadTextFile(materialFile.wstring(), materialText)) {
                continue; // 不足はコピー段階で失敗として数えられる
            }
            const std::set<std::string> before = assetPaths;
            CollectMaterialTexturePaths(materialText, assetPaths);
            CollectMaterialTextureUsages(materialText, textureUsages);
            for (const std::string& added : assetPaths) {
                if (before.count(added) == 0) {
                    pending.push_back(added);
                }
            }
        }
    }

    // モデルが参照する外部テクスチャも集める（FBXのテクスチャ参照は
    // シーン走査だけでは漏れるため、モデルを読み込んで展開する）。
    // 読み込んだモデルデータは後段のクッキングでも使う。
    std::map<std::string, Engine::CookedModelData> loadedModels;
    {
        std::vector<std::string> modelPaths;
        for (const std::string& path : assetPaths) {
            if (ClassifyAssetPath(path) == AssetKind::Model) {
                modelPaths.push_back(path);
            }
        }
        for (const std::string& modelPath : modelPaths) {
            const fs::path relative(std::u8string(modelPath.begin(), modelPath.end()));
            const fs::path fullPath = projectDir / relative;
            Engine::CookedModelData model;
            const bool isFbx = Core::Utf8ExtensionLower(modelPath) == ".fbx";
            const bool loaded =
                isFbx ? Engine::LoadFbxModel(fullPath.wstring(), model.vertices,
                                             model.indices, model.subMeshes,
                                             model.skeleton)
                      : Engine::LoadObjModel(fullPath.wstring(), model.vertices,
                                             model.indices);
            if (!loaded ||
                !Engine::SanitizeLoadedModel(model.vertices, model.indices,
                                             model.subMeshes, model.skeleton)) {
                continue; // 不足・不正はコピー段階で失敗として数えられる
            }
            // サブメッシュの外部テクスチャを解決して収集する
            // （描画側と同じ解決規則: モデルと同じフォルダ基準）。
            const std::string modelDir = Core::Utf8ParentPath(modelPath);
            const auto addTexture = [&](const Engine::ModelTextureInfo& info,
                                        Engine::TextureUsage usage) {
                if (!info.embedded.empty() || info.fileName.empty()) {
                    return;
                }
                std::string normalized = info.fileName;
                std::replace(normalized.begin(), normalized.end(), '\\', '/');
                const std::string candidate = Core::JoinUtf8Path(modelDir, normalized);
                const std::string candidateByName =
                    Core::JoinUtf8Path(modelDir, Core::Utf8FileName(normalized));
                const auto exists = [&projectDir](const std::string& path) {
                    std::error_code ec;
                    return !path.empty() &&
                           fs::exists(projectDir / fs::path(std::u8string(
                                                       path.begin(), path.end())),
                                      ec);
                };
                std::string resolved;
                if (exists(candidate)) {
                    resolved = candidate;
                } else if (exists(candidateByName)) {
                    resolved = candidateByName;
                }
                if (!resolved.empty()) {
                    assetPaths.insert(resolved);
                    textureUsages[resolved].insert(usage);
                }
            };
            for (const Engine::ModelSubMesh& sub : model.subMeshes) {
                addTexture(sub.texture, Engine::TextureUsage::Color);
                addTexture(sub.normalTexture, Engine::TextureUsage::Normal);
                addTexture(sub.roughnessTexture, Engine::TextureUsage::Data);
                addTexture(sub.metallicTexture, Engine::TextureUsage::Data);
                addTexture(sub.ambientOcclusionTexture, Engine::TextureUsage::Data);
                if (sub.emissiveIntensity > 0.0f) {
                    addTexture(sub.emissiveTexture, Engine::TextureUsage::Color);
                }
            }
            loadedModels.emplace(modelPath, std::move(model));
        }
    }

    // 実行ファイルとシーン（プロジェクト形式では project.json と scenes/）を出力する。
    const std::wstring exeName =
        projectMode ? SanitizeFileName(m_projectSettings.name) : SanitizeFileName(m_scene.name);
    if (!CopyFileW(playerSource.c_str(), (outputDir / (exeName + L".exe")).wstring().c_str(),
                   FALSE)) {
        ShowResult("Build Failed", "Could not copy the player executable.");
        return;
    }
    if (projectMode) {
        if (!CopyFileW(m_projectPath.c_str(), (outputDir / L"project.json").wstring().c_str(),
                       FALSE)) {
            ShowResult("Build Failed", "Could not copy project.json.");
            return;
        }
        std::error_code error;
        fs::create_directories(outputDir / L"scenes", error);
        for (const fs::path& sceneFile : sceneFiles) {
            if (!CopyFileW(sceneFile.wstring().c_str(),
                           (outputDir / L"scenes" / sceneFile.filename()).wstring().c_str(),
                           FALSE)) {
                ShowResult("Build Failed", "Could not copy a scene file.");
                return;
            }
        }
    } else {
        if (!WriteTextFile((outputDir / L"scene.json").wstring(), m_scene.Serialize())) {
            ShowResult("Build Failed", "Could not write scene.json to the output folder.");
            return;
        }
    }

    // C#スクリプトをコンパイルし、実行に必要なファイルを同梱する。
    const bool hasScripts = !scriptPaths.empty();
    if (hasScripts) {
        if (!m_scriptSystem.CompileScriptPaths(scriptPaths)) {
            ShowResult("Build Failed",
                       "C# script compilation failed. See the Console for details.");
            return;
        }
        const fs::path exeDir(GetExeDirectory());
        const auto copyScriptingFile = [&outputDir](const fs::path& source) {
            return CopyFileW(source.wstring().c_str(),
                             (outputDir / source.filename()).wstring().c_str(), FALSE) != FALSE;
        };
        bool copiedScripting = copyScriptingFile(fs::path(m_scriptSystem.GetCompiledAssemblyPath()));
        // スクリプト実行基盤（MuDX.Scriptingと依存DLL）をexeの隣からコピーする。
        std::error_code error;
        for (const auto& entry : fs::directory_iterator(exeDir, error)) {
            const std::string name = entry.path().filename().string();
            const bool isScriptingFile =
                name.rfind("MuDX.Scripting.", 0) == 0 ||
                name.rfind("Microsoft.CodeAnalysis", 0) == 0 ||
                name == "System.Collections.Immutable.dll" ||
                name == "System.Reflection.Metadata.dll";
            if (entry.is_regular_file() && isScriptingFile) {
                copiedScripting = copyScriptingFile(entry.path()) && copiedScripting;
            }
        }
        if (!copiedScripting) {
            ShowResult("Build Failed",
                       "Could not copy scripting files. Build the MuDX.Scripting project "
                       "so its output is next to the editor.");
            return;
        }
    }

    // 参照アセットを相対パスを保ってコピーする（.csはコンパイル済みDLLで代替）。
    int copiedAssets = 0;
    int failedAssets = 0;
    for (const std::string& relativePath : assetPaths) {
        const fs::path relative(std::u8string(relativePath.begin(), relativePath.end()));
        const fs::path source = projectDir / relative;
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

    // アセットのクッキング: インポート設定（.meta.json）と変換済みデータ
    // （圧縮テクスチャ）を同梱し、Playerが変換なしで読めるようにする。
    // 変換に失敗したテクスチャは原本から読まれるため、ビルド自体は止めない。
    int cookedTextures = 0;
    {
        Engine::TextureImporter cooker;
        const Engine::TextureFormatSupport support =
            m_sceneRenderer.GetTextureFormatSupport();
        const auto cookTexture = [&](const std::string& path,
                                     Engine::TextureUsage usage) {
            const fs::path relative(std::u8string(path.begin(), path.end()));
            const fs::path fullPath = projectDir / relative;
            const Engine::TextureImportSettings settings =
                Engine::LoadTextureImportSettings(GetProjectDirectory(), path);
            const Engine::TextureProcessOptions options =
                Engine::ResolveTextureProcessOptions(settings, usage,
                                                     Engine::DefaultTextureSrgb(usage),
                                                     support);
            Engine::ProcessedTexture processed;
            if (!cooker.ImportSync(path, fullPath.wstring(), GetProjectDirectory(),
                                   options, processed)) {
                Core::LogWarning("Build: texture cooking failed: " + path);
                return;
            }
            // キャッシュファイルの場所を再計算して出力先へコピーする。
            std::vector<std::uint8_t> bytes;
            if (!Engine::ReadFileBytes(fullPath.wstring(), bytes)) {
                return;
            }
            const fs::path cacheFile(Engine::TextureCacheFilePath(
                GetProjectDirectory(), path, Engine::HashBytes(bytes),
                Engine::TextureSettingsFingerprint(options)));
            std::error_code error;
            fs::create_directories(outputDir / L".mudx" / L"import", error);
            if (CopyFileW(cacheFile.wstring().c_str(),
                          (outputDir / L".mudx" / L"import" / cacheFile.filename())
                              .wstring()
                              .c_str(),
                          FALSE)) {
                ++cookedTextures;
            }
        };
        for (const auto& [path, usages] : textureUsages) {
            for (const Engine::TextureUsage usage : usages) {
                cookTexture(path, usage);
            }
        }
        // 用途不明のテクスチャ（スクリプト参照・スカイ等）も
        // 色と2Dの両用途でクックしておく。
        for (const std::string& path : assetPaths) {
            if (ClassifyAssetPath(path) == AssetKind::Texture &&
                textureUsages.count(path) == 0) {
                cookTexture(path, Engine::TextureUsage::Color);
                cookTexture(path, Engine::TextureUsage::Sprite);
            }
        }
        // モデルもクックする（LOD付きメッシュを同梱する）。
        for (auto& [modelPath, model] : loadedModels) {
            const fs::path relative(std::u8string(modelPath.begin(), modelPath.end()));
            const fs::path fullPath = projectDir / relative;
            std::vector<std::uint8_t> bytes;
            if (!Engine::ReadFileBytes(fullPath.wstring(), bytes)) {
                continue;
            }
            const Engine::ModelImportSettings settings =
                Engine::LoadModelImportSettings(GetProjectDirectory(), modelPath);
            std::vector<char> morphReferenced(model.vertices.size(), 0);
            for (const Engine::ModelBlendShapeChannel& channel :
                 model.skeleton.blendShapes) {
                for (const Engine::ModelBlendShapeChannel::Entry& entry :
                     channel.entries) {
                    if (entry.vertex < morphReferenced.size()) {
                        morphReferenced[entry.vertex] = 1;
                    }
                }
            }
            model.lods = Engine::GenerateMeshLods(model.vertices, model.indices,
                                                  model.subMeshes, settings,
                                                  morphReferenced);
            const std::uint64_t contentHash = Engine::HashBytes(bytes);
            const std::uint64_t fingerprint =
                Engine::ModelSettingsFingerprint(settings);
            const std::vector<std::uint8_t> cooked =
                Engine::SerializeCookedModel(model, contentHash, fingerprint);
            if (cooked.empty()) {
                continue;
            }
            const fs::path cacheFile(Engine::ModelCacheFilePath(
                GetProjectDirectory(), modelPath, contentHash, fingerprint));
            if (Engine::WriteFileBytesAtomically(cacheFile.wstring(), cooked)) {
                std::error_code error;
                fs::create_directories(outputDir / L".mudx" / L"import", error);
                if (CopyFileW(cacheFile.wstring().c_str(),
                              (outputDir / L".mudx" / L"import" / cacheFile.filename())
                                  .wstring()
                                  .c_str(),
                              FALSE)) {
                    ++cookedTextures; // クック済みアセット数として数える
                }
            }
        }
        // インポート設定ファイルもアセットの隣へコピーする。
        for (const std::string& path : assetPaths) {
            const std::string metaRelative = Engine::ImportMetaPath(path);
            const fs::path metaRelativePath(
                std::u8string(metaRelative.begin(), metaRelative.end()));
            const fs::path metaSource = projectDir / metaRelativePath;
            if (fs::exists(metaSource)) {
                CopyFileW(metaSource.wstring().c_str(),
                          (outputDir / metaRelativePath).wstring().c_str(), FALSE);
            }
        }
    }

    Core::LogInfo("Editor: game built");
    std::string message =
        "The game was built to the selected folder.\n"
        "Run the .exe there to play. Keep the other files next to it.\n"
        "Assets copied: " +
        std::to_string(copiedAssets) +
        "\nCooked assets: " + std::to_string(cookedTextures);
    if (projectMode) {
        message += "\nScenes: " + std::to_string(sceneFiles.size()) +
                   " (starts from " + m_projectSettings.startScene + ")";
    }
    if (hasScripts) {
        message += "\nThis game uses C# scripts, so the .NET 8 runtime is required to run it.";
    }
    if (failedAssets > 0) {
        message += " (failed: " + std::to_string(failedAssets) + ", see Console)";
    }
    ShowResult("Build Succeeded", message);
}

void EditorScene::StartPlay() {
    namespace fs = std::filesystem;
    // Play中にエディタが落ちても編集状態を復旧できるよう、
    // 未保存変更があればPlay開始前に復旧ファイルへ書き出す。
    if (IsSceneDirty()) {
        WriteAutosaveNow();
    }
    // マテリアルの未確定編集があればPlay開始前に確定する
    // （Play中は共有マテリアルの編集を無効化するため）。
    CommitMaterialPreview();
    CommitUndoIfChanged();
    m_playSnapshot = m_scene.Serialize();
    m_undoHistory.SetLastCommitted(m_playSnapshot, CurrentMaterialAuxiliary());
    m_playing = true;
    // 現在のシーンの相対パスを覚えておく（Scene.Reload と遷移の基準）。
    m_playScenePath.clear();
    if (!m_scenePath.empty()) {
        std::string relativeUtf8;
        if (TryMakeProjectRelativePath(fs::path(m_scenePath),
                                       fs::path(GetProjectDirectory()), relativeUtf8)) {
            m_playScenePath = relativeUtf8;
        }
    }
    m_playInitialScenePath = m_playScenePath;
    m_gizmoDragging = false;
    CancelViewTransition(); // Play中は視点補間を止める（Sceneビューは手動操作のみ）
    // Play開始時はGameパネルを表示して前面化する（閉じていても遊べるように）。
    m_showGameView = true;
    m_gameFocusRequested = true;
    m_gameDragCaptured = false;
    m_sceneDragActive = false;
    // ゲーム入力はGameパネルへのホバー/フォーカスで有効化される。
    // 開始直後は無効から始め、Playボタンを押すまでの入力を混入させない。
    m_engine->GetInput().SetGameInputEnabled(false);
    // 一時停止は解除して開始し、時間倍率は前回の設定を引き継ぐ。
    // 前回のPlayの蓄積が残らないよう時計を初期化する。
    m_paused = false;
    m_engine->SetPaused(false);
    m_engine->SetTimeScale(m_timeScale);
    m_engine->ResetSimulationClock();
    // システム側の開始処理を先に済ませ、スクリプトのStart()での
    // アニメーションパラメータ設定等が初期化で消えないようにする。
    m_particleSystem.StartScene(m_scene);
    m_animationSystem.StartScene(m_scene);
    m_engine->GetAudio().PlaySceneSources(m_scene);
    // Playボタンを押すまでのマウス移動などが最初のステップへ混入しないよう破棄する。
    // 前回のPlayで注入された押下状態が残っていた場合もここで解放する。
    m_engine->GetInput().ReleaseInjectedState();
    m_platformInputForwarded = false;
    m_platformWasMainForeground = true;
    m_forwardedMouseDown[0] = m_forwardedMouseDown[1] = m_forwardedMouseDown[2] = false;
    m_engine->GetInput().ClearStepState();
    m_screenUi.Reset();
    m_engine->GetInput().SetUiMouseConsumed(false);
    m_scriptSystem.Start(m_scene, &m_engine->GetInput());
    Core::LogInfo("Editor: play started");
}

void EditorScene::StopPlay() {
    // プラットフォームウィンドウから注入された押下状態を解放する
    // （編集モードや次のPlayへ入りっぱなしのキーを残さない）。
    m_engine->GetInput().ReleaseInjectedState();
    m_platformInputForwarded = false;
    m_platformWasMainForeground = true;
    m_forwardedMouseDown[0] = m_forwardedMouseDown[1] = m_forwardedMouseDown[2] = false;
    m_scriptSystem.Stop();
    m_screenUi.Reset();
    m_engine->GetInput().SetUiMouseConsumed(false);
    // ゲーム入力ゲートはPlay中だけ使うため、編集モードへ戻すときに有効へ戻す。
    m_engine->GetInput().SetGameInputEnabled(true);
    m_gameDragCaptured = false;
    m_sceneDragActive = false;
    m_uiDragActive = false;
    m_engine->GetAudio().StopAll();
    // StopAll は一時停止状態を保持するため、Play終了時は明示的に解除する
    // （編集プレビューや次回Playの音が無音で始まらないように）。
    m_engine->GetAudio().ResumeAll();
    m_scene.Deserialize(m_playSnapshot);
    m_particleSystem.Reset(); // Play中の粒子状態を編集プレビューに持ち越さない。
    m_animationSystem.Reset();
    m_undoHistory.SetLastCommitted(m_playSnapshot, CurrentMaterialAuxiliary());
    m_playing = false;
    // 一時停止中にStopしても正しく復元され、次回Playへ状態を持ち越さない。
    m_paused = false;
    m_engine->SetPaused(false);
    m_engine->ResetSimulationClock();
    m_playInitialScenePath.clear();
    m_gizmoDragging = false;
    PruneSelection();
    Core::LogInfo("Editor: play stopped, scene restored");
}

void EditorScene::SetPlayPaused(bool paused) {
    if (!m_playing || m_paused == paused) {
        return;
    }
    m_paused = paused;
    m_engine->SetPaused(paused);
    // 一時停止・再開の操作（ボタンやショートカット）の入力がスクリプトへ
    // 漏れないよう、マウス入力を物理的な離上まで抑止する。
    m_engine->GetInput().SuppressMouseUntilRelease();
    // 音声も連動させる。再開時は続きから鳴る（ボイス位置を保持しているため）。
    if (paused) {
        m_engine->GetAudio().PauseAll();
    } else {
        m_engine->GetAudio().ResumeAll();
    }
    Core::LogInfo(paused ? "Editor: play paused" : "Editor: play resumed");
}

void EditorScene::RequestStepFrame() {
    if (!m_playing) {
        return;
    }
    // 再生中に押されたら、まず一時停止してから1ステップ進める（Unity風）。
    // 音声はコマ送りでは進めない（無音のまま位置を保つ）。
    if (!m_paused) {
        SetPlayPaused(true);
    }
    // Stepボタンの押し続けがスクリプトのマウス押下にならないよう抑止する。
    m_engine->GetInput().SuppressMouseUntilRelease();
    m_engine->RequestStep();
}

bool EditorScene::CanCopyToEditScene() const {
    // 書き戻し先はPlay開始時のシーン。遷移先シーンではIDの対応が取れないため不可
    // （開始シーンへ戻る遷移・再読み込みではIDが安定するため可）。
    // パス表記の揺れ（区切り文字や "./"）で同一シーンを別物と誤判定しないよう
    // 正規化してから比較する。
    return m_playing &&
           NormalizePlayScenePath(m_playScenePath) == NormalizePlayScenePath(m_playInitialScenePath);
}

void EditorScene::CopySelectionToEditScene() {
    if (!CanCopyToEditScene() || m_selectedIds.empty()) {
        return;
    }
    Engine::Scene editScene;
    if (!editScene.Deserialize(m_playSnapshot)) {
        Core::LogError("Editor: copy to edit scene failed: edit snapshot is invalid");
        return;
    }
    const PlayEditCopyResult result =
        CopyPlayValuesToEditScene(editScene, m_scene, m_selectedIds);
    for (std::uint32_t skippedId : result.skipped) {
        Core::LogError("Editor: copy to edit scene skipped entity " +
                       std::to_string(skippedId) +
                       " (deleted during play or not in the edit scene)");
    }
    if (result.copied == 0) {
        return;
    }
    const std::string copiedJson = editScene.Serialize();
    if (copiedJson == m_playSnapshot) {
        // 値が変わっていないコピーではUndo履歴に触らない
        // （無駄な履歴追加とRedoの消去を避ける）。
        Core::LogInfo("Editor: copy to edit scene made no changes");
        return;
    }
    // 書き戻し前の編集シーンをUndo履歴へ積む（Stop後のCtrl+Zで戻せる）。
    m_undoHistory.PushSnapshot(m_playSnapshot, "Play中の編集をコピー",
                               CurrentMaterialAuxiliary());
    m_playSnapshot = copiedJson;
    m_undoHistory.SetLastCommitted(m_playSnapshot, CurrentMaterialAuxiliary());
    // Play中に落ちてもコピーした値が残るよう、編集スナップショットを
    // 復旧ファイルへ書き出す。
    WriteAutosaveJson(m_playSnapshot);
    Core::LogInfo("Editor: copied " + std::to_string(result.copied) +
                  " entit(ies) to the edit scene");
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

std::wstring EditorScene::GetProjectDirectory() const {
    if (!m_projectPath.empty()) {
        return std::filesystem::path(m_projectPath).parent_path().wstring();
    }
    return GetSceneDirectory();
}

void EditorScene::RefreshAssetBaseDirectory() {
    // 基準フォルダが変わると同じ相対パスでも実体が違うため、サムネイルを作り直す。
    m_thumbnails.clear();
    m_thumbnailQueue = ThumbnailWorkQueue{};
    m_assetStamps.clear();
    m_cachedAssetPaths.clear();
    m_sceneRenderer.SetAssetBaseDirectory(GetProjectDirectory());
    m_scriptSystem.SetAssetBaseDirectory(GetProjectDirectory());
    m_animationSystem.SetAssetBaseDirectory(GetProjectDirectory());
    m_engine->GetAudio().SetAssetBaseDirectory(GetProjectDirectory());
    m_scriptSystem.SetAudioSystem(&m_engine->GetAudio());
    m_scriptSystem.SetParticleSystem(&m_particleSystem);
    m_scriptSystem.SetAnimationSystem(&m_animationSystem);
    m_scriptSystem.SetScreenUiSystem(&m_screenUi);
}

std::string EditorScene::ImportAssetFile(const std::wstring& sourcePath) {
    namespace fs = std::filesystem;
    const fs::path source(sourcePath);
    const fs::path sceneDir(GetProjectDirectory());

    // シーンフォルダ配下なら、そのまま相対パスで参照する。
    std::error_code error;
    std::string relativeUtf8;
    if (TryMakeProjectRelativePath(source, sceneDir, relativeUtf8)) {
        return relativeUtf8;
    }

    // 配下でなければ assets/ フォルダへコピーして取り込む。
    const fs::path assetsDir = sceneDir / L"assets";
    fs::create_directories(assetsDir, error);
    fs::path destination = assetsDir / source.filename();
    for (int suffix = 1; fs::exists(destination, error) &&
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
    if (m_playing) {
        return; // Play中のエンティティ作成は構造変更のため不可
    }
    if (IsScriptPath(relativePath)) {
        // スクリプトアセットはスクリプト付きエンティティとして配置する。
        // path::string() はWindowsではANSIコードページ変換になるため、日本語ファイル名でも
        // UTF-8のまま扱えるようワイド文字列経由で変換する。
        const std::string stem = WideToUtf8(
            std::filesystem::path(std::u8string(relativePath.begin(), relativePath.end()))
                .stem()
                .generic_wstring());
        Engine::Entity& entity = m_scene.CreateEntity(stem.empty() ? "Script" : stem);
        Engine::ScriptComponent script;
        script.scriptPath = relativePath;
        entity.script = script;
        SetSingleSelection(entity.id);
    } else if (IsModelPath(relativePath)) {
        Engine::Entity& entity = m_scene.CreateEntity("Model");
        entity.meshRenderer = Engine::MeshRendererComponent{
            Engine::MeshType::Custom, {1.0f, 1.0f, 1.0f, 1.0f}, false, 1.0f, {}, relativePath};
        SetSingleSelection(entity.id);
    } else if (IsTexturePath(relativePath)) {
        // 画像アセットはスプライトとして配置する。
        Engine::Entity& entity = m_scene.CreateEntity("Sprite");
        entity.transform.position = {0.0f, 0.5f, 0.0f};
        Engine::SpriteRendererComponent sprite;
        sprite.texturePath = relativePath;
        entity.spriteRenderer = sprite;
        SetSingleSelection(entity.id);
    } else if (IsMaterialPath(relativePath)) {
        // マテリアルアセットは質感を確認できる立方体として配置する。
        Engine::Entity& entity = m_scene.CreateEntity("Cube");
        entity.transform.position = {0.0f, 0.5f, 0.0f};
        Engine::MeshRendererComponent mesh;
        mesh.mesh = Engine::MeshType::Cube;
        mesh.materialPath = relativePath;
        entity.meshRenderer = mesh;
        SetSingleSelection(entity.id);
    }
}

bool EditorScene::LoadPrefabText(const std::string& relativePath, std::string& outText) {
    namespace fs = std::filesystem;
    fs::path fullPath;
    std::string normalized;
    if (!TryResolveProjectPath(fs::path(GetProjectDirectory()), relativePath, fullPath,
                               normalized)) {
        Core::LogError("Editor: prefab path escapes the project folder: " + relativePath);
        return false;
    }
    return ReadTextFile(fullPath.wstring(), outText);
}

bool EditorScene::SubtreeLinksToPrefab(std::uint32_t rootId,
                                       const std::string& relativePath) const {
    // サブツリーのIDを集める（循環した親子関係でも止まるよう訪問済みで管理）。
    std::vector<std::uint32_t> ids{rootId};
    for (std::size_t i = 0; i < ids.size(); ++i) {
        for (const Engine::Entity& entity : m_scene.GetEntities()) {
            if (entity.parentId == ids[i] &&
                std::find(ids.begin(), ids.end(), entity.id) == ids.end()) {
                ids.push_back(entity.id);
            }
        }
    }
    for (std::uint32_t id : ids) {
        if (id == rootId) {
            continue; // ルート自身のリンクはプレハブ保存時に外れる
        }
        const Engine::Entity* entity = m_scene.FindEntity(id);
        if (entity && !entity->prefabPath.empty() &&
            IsSamePrefabPath(entity->prefabPath, relativePath)) {
            return true;
        }
    }
    return false;
}

bool EditorScene::IsInsideOwnPrefabInstance(const std::string& relativePath,
                                            std::uint32_t parentId) const {
    // 配置先から親を辿り、同じプレハブのインスタンスルートがあれば内部への配置。
    std::vector<std::uint32_t> visited;
    const Engine::Entity* current = m_scene.FindEntity(parentId);
    while (current &&
           std::find(visited.begin(), visited.end(), current->id) == visited.end()) {
        visited.push_back(current->id);
        if (!current->prefabPath.empty() &&
            IsSamePrefabPath(current->prefabPath, relativePath)) {
            return true;
        }
        current = current->parentId != 0 ? m_scene.FindEntity(current->parentId) : nullptr;
    }
    return false;
}

EditorScene::PrefabWriteResult EditorScene::WritePrefabAndUpdateFollowers(
    std::uint32_t excludeRootId, const std::string& relativePath,
    const std::string& prefabJson) {
    namespace fs = std::filesystem;
    PrefabWriteResult result;
    if (prefabJson.empty()) {
        result.error = "The prefab content is empty.";
        return result;
    }
    fs::path fullPath;
    std::string normalized;
    if (!TryResolveProjectPath(fs::path(GetProjectDirectory()), relativePath, fullPath,
                               normalized)) {
        result.error = "The prefab path is outside the project folder:\n" + relativePath;
        return result;
    }
    // 書き込む内容が自己参照サイクルにならないか検査する
    // （書き込み元のサブツリー内に同じプレハブへのリンクがある場合）。
    if (SubtreeLinksToPrefab(excludeRootId, normalized)) {
        result.error =
            "The prefab would contain an instance of itself, which creates a cycle.\n"
            "Remove the nested instance of this prefab, or unpack it, then try again:\n" +
            normalized;
        Core::LogError("Editor: prefab write rejected (self reference): " + normalized);
        return result;
    }
    // 書き込み前に展開可能性を試す（間接サイクル・ネスト先ファイル欠落・
    // 壊れたJSONを、ファイルと追随先を壊す前に止める）。
    // 書き込み先パスへの読み込みは新しい内容で応答し、書き込み後の状態で試す。
    {
        Engine::Scene trialScene;
        const Engine::Scene::PrefabLoader trialLoader =
            [this, &normalized, &prefabJson](const std::string& path, std::string& out) {
                if (IsSamePrefabPath(path, normalized)) {
                    out = prefabJson;
                    return true;
                }
                return LoadPrefabText(path, out);
            };
        if (trialScene.InstantiatePrefab(prefabJson, normalized, 0, trialLoader) == 0) {
            result.error =
                "The prefab cannot be expanded (a nested prefab may be missing, "
                "broken, or cyclic). The file was not changed:\n" +
                normalized;
            Core::LogError("Editor: prefab write rejected (expansion check failed): " +
                           normalized);
            return result;
        }
    }
    std::error_code error;
    fs::create_directories(fullPath.parent_path(), error);
    if (!WriteTextFile(fullPath.wstring(), prefabJson)) {
        result.error = "Could not write the prefab file:\n" + normalized;
        return result;
    }
    result.written = true;
    // プレハブファイルの内容が変わったため、参照先表示の走査キャッシュを作り直す。
    m_assetRefCacheValid = false;

    // 他のインスタンスを追随させる（外側から処理し、内側は外側の置換で作り直される）。
    // 比較は正規化パスで行い、大文字小文字・区切り違いを取りこぼさない。
    std::vector<std::uint32_t> followers;
    for (const Engine::Entity& entity : m_scene.GetEntities()) {
        if (entity.id != excludeRootId && !entity.prefabPath.empty() &&
            IsSamePrefabPath(entity.prefabPath, normalized)) {
            followers.push_back(entity.id);
        }
    }
    const auto depthOf = [this](std::uint32_t id) {
        int depth = 0;
        std::vector<std::uint32_t> visited;
        const Engine::Entity* current = m_scene.FindEntity(id);
        while (current && current->parentId != 0 &&
               std::find(visited.begin(), visited.end(), current->id) == visited.end()) {
            visited.push_back(current->id);
            ++depth;
            current = m_scene.FindEntity(current->parentId);
        }
        return depth;
    };
    std::sort(followers.begin(), followers.end(),
              [&](std::uint32_t a, std::uint32_t b) { return depthOf(a) < depthOf(b); });
    for (std::uint32_t followerId : followers) {
        const Engine::Entity* follower = m_scene.FindEntity(followerId);
        if (!follower) {
            continue; // 外側の置換で作り直し済み
        }
        const std::string followerName = follower->name;
        if (m_scene.ReplacePrefabInstance(followerId, prefabJson, MakePrefabLoader()) == 0) {
            result.failedFollowers.push_back(followerName);
            Core::LogError("Editor: prefab follower update failed: " + followerName +
                           " (" + normalized + ")");
        }
    }
    return result;
}

Engine::Scene::PrefabLoader EditorScene::MakePrefabLoader() {
    return [this](const std::string& prefabPath, std::string& outJsonText) {
        return LoadPrefabText(prefabPath, outJsonText);
    };
}

void EditorScene::InstantiatePrefabAsset(const std::string& relativePath, std::uint32_t parentId,
                                         const Core::Vec3* worldPosition) {
    if (m_playing) {
        return;
    }
    // 自分のインスタンス内部への配置は、後のApplyで自己参照サイクルになるため防ぐ。
    if (parentId != 0 && IsInsideOwnPrefabInstance(relativePath, parentId)) {
        ShowResult("Instantiate Prefab Failed",
                   "A prefab cannot be placed inside its own instance:\n" + relativePath);
        Core::LogError("Editor: prefab placement inside its own instance rejected: " +
                       relativePath);
        return;
    }
    std::string prefabJson;
    if (!LoadPrefabText(relativePath, prefabJson)) {
        ShowResult("Instantiate Prefab Failed", "Could not read the prefab file:\n" + relativePath);
        return;
    }
    const std::uint32_t newId =
        m_scene.InstantiatePrefab(prefabJson, relativePath, parentId, MakePrefabLoader());
    if (newId == 0) {
        ShowResult("Instantiate Prefab Failed",
                   "Could not instantiate the prefab (see Console for details):\n" + relativePath);
        return;
    }
    if (worldPosition) {
        if (Engine::Entity* placed = m_scene.FindEntity(newId)) {
            m_scene.SetWorldPosition(*placed, *worldPosition);
        }
    }
    SetSingleSelection(newId);
    m_selectionAnchorId = newId;
    Core::LogInfo("Editor: prefab instantiated");
}

void EditorScene::CreatePrefabsFromSelection() {
    if (m_playing) {
        return;
    }
    namespace fs = std::filesystem;
    const std::vector<std::uint32_t> roots = SelectionRoots();
    if (roots.empty()) {
        return;
    }
    const fs::path projectDir(GetProjectDirectory());
    std::error_code error;
    fs::create_directories(projectDir / L"assets", error);

    // プレハブ1件を保存してリンクする。保存先の検証（プロジェクト内・
    // assets/ 配下）を書き込みより先に行い、検証に落ちた場合は書かない。
    // Projectパネルは assets/ 配下だけを走査するため、保存先もそこに限る
    // （保存したプレハブがパネルに出ない状態を作らない）。
    // 既存ファイルの上書き時は、Applyと同じく他インスタンスを追随させる。
    struct SaveOutcome {
        bool saved = false;
        std::string error;
        std::vector<std::string> failedFollowers;
    };
    const auto saveOne = [&](std::uint32_t rootId, const fs::path& destination) {
        SaveOutcome outcome;
        std::string relativePath;
        if (!TryMakeProjectRelativePath(destination, projectDir, relativePath)) {
            outcome.error = "The prefab must be saved inside the project folder.";
            return outcome;
        }
        std::string normalized;
        if (!NormalizeProjectRelativePath(relativePath, normalized) ||
            !IsUnderAssetsDirectory(normalized)) {
            outcome.error = "The prefab must be saved under the project's assets/ folder:\n" +
                            relativePath;
            return outcome;
        }
        const std::string prefabJson = m_scene.SerializePrefab(rootId);
        const PrefabWriteResult writeResult =
            WritePrefabAndUpdateFollowers(rootId, normalized, prefabJson);
        if (!writeResult.written) {
            outcome.error = writeResult.error;
            return outcome;
        }
        if (Engine::Entity* entity = m_scene.FindEntity(rootId)) {
            entity->prefabPath = normalized;
        }
        outcome.saved = true;
        outcome.failedFollowers = writeResult.failedFollowers;
        return outcome;
    };
    // 追随失敗をまとめて知らせる文面を作る（無言の部分適用にしない）。
    const auto followerFailureText = [](const std::vector<std::string>& failed) {
        std::string text = "\n\n" + std::to_string(failed.size()) +
                           " instance(s) could not be updated and kept their old content:";
        for (const std::string& name : failed) {
            text += "\n- " + name;
        }
        text += "\nSee the Console for details.";
        return text;
    };

    if (roots.size() == 1) {
        const Engine::Entity* entity = m_scene.FindEntity(roots[0]);
        if (!entity) {
            return;
        }
        const std::wstring defaultName = SanitizeFileName(entity->name) + L".prefab.json";
        std::wstring chosen = ShowFileDialog(m_engine->GetWindow().GetHandle(), true,
                                             DialogKind::Prefab, defaultName,
                                             (projectDir / L"assets").wstring());
        if (chosen.empty()) {
            return;
        }
        fs::path destination(chosen);
        if (!AssetPathHasExtension(WideToUtf8(destination.generic_wstring()), ".prefab.json")) {
            destination += L".prefab.json";
        }
        const SaveOutcome outcome = saveOne(roots[0], destination);
        if (!outcome.saved) {
            ShowResult("Create Prefab Failed", outcome.error);
            return;
        }
        if (!outcome.failedFollowers.empty()) {
            ShowResult("Create Prefab",
                       "The prefab was saved." + followerFailureText(outcome.failedFollowers));
        }
        Core::LogInfo("Editor: prefab created");
        return;
    }

    // 複数選択時はダイアログを繰り返さず、assets/ 配下へ名前で直接保存する。
    int savedCount = 0;
    std::vector<std::string> failures;
    for (std::uint32_t rootId : roots) {
        const Engine::Entity* entity = m_scene.FindEntity(rootId);
        if (!entity) {
            continue;
        }
        fs::path destination =
            projectDir / L"assets" / (SanitizeFileName(entity->name) + L".prefab.json");
        for (int suffix = 1; fs::exists(destination); ++suffix) {
            destination = projectDir / L"assets" /
                          (SanitizeFileName(entity->name) + L"_" + std::to_wstring(suffix) +
                           L".prefab.json");
        }
        const SaveOutcome outcome = saveOne(rootId, destination);
        if (outcome.saved) {
            ++savedCount;
            for (const std::string& name : outcome.failedFollowers) {
                failures.push_back(name);
            }
        } else {
            failures.push_back(entity->name + ": " + outcome.error);
        }
    }
    std::string message = std::to_string(savedCount) + " prefab(s) saved under assets/.";
    if (!failures.empty()) {
        message += "\n\n" + std::to_string(failures.size()) + " item(s) had problems:";
        for (const std::string& failure : failures) {
            message += "\n- " + failure;
        }
    }
    ShowResult("Create Prefabs", message);
    Core::LogInfo("Editor: prefabs created");
}

void EditorScene::ExecutePendingPrefabAction() {
    const PrefabAction action = m_pendingPrefabAction;
    const std::uint32_t rootId = m_pendingPrefabRootId;
    m_pendingPrefabAction = PrefabAction::None;
    m_pendingPrefabRootId = 0;
    if (action == PrefabAction::None || m_playing) {
        return;
    }
    const Engine::Entity* root = m_scene.FindEntity(rootId);
    if (!root || root->prefabPath.empty()) {
        return;
    }
    const std::string prefabPath = root->prefabPath;

    if (action == PrefabAction::Unpack) {
        m_scene.UnpackPrefabInstance(rootId);
        Core::LogInfo("Editor: prefab unpacked");
        return;
    }
    if (action == PrefabAction::Revert) {
        std::string prefabJson;
        if (!LoadPrefabText(prefabPath, prefabJson)) {
            ShowResult("Revert Prefab Failed", "Could not read the prefab file:\n" + prefabPath);
            return;
        }
        const std::uint32_t newId =
            m_scene.ReplacePrefabInstance(rootId, prefabJson, MakePrefabLoader());
        if (newId == 0) {
            ShowResult("Revert Prefab Failed",
                       "Could not revert the prefab (see Console for details).");
            return;
        }
        SetSingleSelection(newId);
        m_selectionAnchorId = newId;
        Core::LogInfo("Editor: prefab reverted");
        return;
    }
    // Apply: インスタンスの内容でプレハブファイルを上書きし、他のインスタンスを追随させる。
    // ファイルの変更はUndo対象外（シーン側の追随だけがUndoで戻る）。
    // サイクル・展開不能が見込まれる場合は書き込まず、追随失敗は件数と
    // 対象をポップアップで知らせる（無言の部分適用にしない）。
    const std::string prefabJson = m_scene.SerializePrefab(rootId);
    const PrefabWriteResult writeResult =
        WritePrefabAndUpdateFollowers(rootId, prefabPath, prefabJson);
    if (!writeResult.written) {
        ShowResult("Apply Prefab Failed", writeResult.error);
        return;
    }
    if (!writeResult.failedFollowers.empty()) {
        std::string message = "The prefab file was updated, but " +
                              std::to_string(writeResult.failedFollowers.size()) +
                              " instance(s) could not be updated and kept their old content:";
        for (const std::string& name : writeResult.failedFollowers) {
            message += "\n- " + name;
        }
        message += "\nSee the Console for details.";
        ShowResult("Apply Prefab", message);
    }
    Core::LogInfo("Editor: prefab applied");
}

void EditorScene::ApplyAssetDrop(const std::string& relativePath, bool createEntity) {
    if (m_playing) {
        // Play中は既存コンポーネントへの値の適用だけを受け付ける。
        // エンティティ作成・プレハブ配置・スクリプト差し替えは構造変更のため不可
        // （スクリプトはPlay開始時にコンパイル済みで、差し替えても反映されない）。
        if (createEntity || IsPrefabPath(relativePath) || IsScenePath(relativePath) ||
            IsScriptPath(relativePath)) {
            return;
        }
        Engine::Entity* entity = m_scene.FindEntity(PrimarySelectedId());
        if (!entity) {
            return;
        }
        if (IsAudioPath(relativePath) && entity->audioSource) {
            entity->audioSource->clipPath = relativePath;
            m_engine->GetAudio().RestartSceneSource(m_scene, entity->id);
        } else if (IsFontPath(relativePath) && entity->uiElement &&
                   entity->uiElement->kind != Engine::UiElementKind::Image) {
            entity->uiElement->fontPath = relativePath;
        } else if (IsFontPath(relativePath) && entity->textRenderer) {
            entity->textRenderer->fontPath = relativePath;
        } else if (IsTexturePath(relativePath)) {
            if (entity->uiElement &&
                entity->uiElement->kind != Engine::UiElementKind::Text) {
                entity->uiElement->texturePath = relativePath;
            } else if (entity->spriteRenderer) {
                entity->spriteRenderer->texturePath = relativePath;
            } else if (entity->meshRenderer) {
                entity->meshRenderer->texturePath = relativePath;
                entity->meshRenderer->checkerTexture = false;
            } else if (entity->particleEmitter) {
                entity->particleEmitter->texturePath = relativePath;
            }
        } else if (IsModelPath(relativePath) && entity->meshRenderer) {
            entity->meshRenderer->mesh = Engine::MeshType::Custom;
            entity->meshRenderer->modelPath = relativePath;
        } else if (IsMaterialPath(relativePath) && entity->meshRenderer) {
            // マテリアルの割り当ては値の適用としてPlay中も受け付ける。
            entity->meshRenderer->materialPath = relativePath;
        }
        return;
    }
    // プレハブのドロップは配置する（適用先の概念がないため常に配置）。
    if (IsPrefabPath(relativePath)) {
        InstantiatePrefabAsset(relativePath, 0);
        return;
    }
    // シーンファイルのドロップは、そのシーンを開く。
    if (IsScenePath(relativePath)) {
        if (!m_playing) {
            namespace fs = std::filesystem;
            const fs::path sceneFile =
                fs::path(GetProjectDirectory()) /
                fs::path(std::u8string(relativePath.begin(), relativePath.end()));
            RequestAction(PendingAction::OpenSceneFile, sceneFile.wstring());
        }
        return;
    }
    if (createEntity) {
        CreateEntityFromAsset(relativePath);
        return;
    }
    Engine::Entity* entity = m_scene.FindEntity(PrimarySelectedId());
    if (IsAudioPath(relativePath)) {
        if (entity && entity->audioSource) {
            entity->audioSource->clipPath = relativePath;
            return;
        }
        Engine::Entity& created = m_scene.CreateEntity("Audio Source");
        created.audioSource = Engine::AudioSourceComponent{};
        created.audioSource->clipPath = relativePath;
        SetSingleSelection(created.id);
        return;
    }
    if (IsFontPath(relativePath)) {
        if (entity && entity->uiElement &&
            entity->uiElement->kind != Engine::UiElementKind::Image) {
            entity->uiElement->fontPath = relativePath;
            return;
        }
        if (entity && entity->textRenderer) {
            entity->textRenderer->fontPath = relativePath;
            return;
        }
        Engine::Entity& created = m_scene.CreateEntity("Text");
        created.textRenderer = Engine::TextRendererComponent{};
        created.textRenderer->fontPath = relativePath;
        SetSingleSelection(created.id);
        return;
    }
    if (IsTexturePath(relativePath)) {
        if (entity && entity->uiElement &&
            entity->uiElement->kind != Engine::UiElementKind::Text) {
            entity->uiElement->texturePath = relativePath;
            return;
        }
        if (entity && entity->spriteRenderer) {
            entity->spriteRenderer->texturePath = relativePath;
            return;
        }
        if (entity && entity->meshRenderer) {
            entity->meshRenderer->texturePath = relativePath;
            entity->meshRenderer->checkerTexture = false;
            return;
        }
        if (entity && entity->particleEmitter) {
            entity->particleEmitter->texturePath = relativePath;
            return;
        }
        CreateEntityFromAsset(relativePath);
        return;
    }
    if (IsModelPath(relativePath)) {
        if (entity && entity->meshRenderer) {
            entity->meshRenderer->mesh = Engine::MeshType::Custom;
            entity->meshRenderer->modelPath = relativePath;
            return;
        }
        CreateEntityFromAsset(relativePath);
        return;
    }
    if (IsScriptPath(relativePath)) {
        if (entity) {
            Engine::ScriptComponent script;
            script.scriptPath = relativePath;
            entity->script = script;
            return;
        }
        CreateEntityFromAsset(relativePath);
        return;
    }
    if (IsMaterialPath(relativePath)) {
        if (entity && entity->meshRenderer) {
            AssignMaterialToSelection(relativePath);
            return;
        }
        CreateEntityFromAsset(relativePath);
    }
}

void EditorScene::CreateScriptForEntity(Engine::Entity& entity) {
    if (m_playing) {
        return; // Play中のスクリプト作成・割り当ては構造変更のため不可
    }
    namespace fs = std::filesystem;
    const fs::path assetsDir = fs::path(GetProjectDirectory()) / L"assets";
    std::error_code error;
    fs::create_directories(assetsDir, error);

    // エンティティ名からC#のクラス名として使えるファイル名を作る（PascalCase）。
    std::string fileStem;
    bool capitalizeNext = true;
    for (char c : entity.name) {
        const bool isAlpha = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        const bool isDigit = c >= '0' && c <= '9';
        if (isAlpha || isDigit) {
            if (capitalizeNext && c >= 'a' && c <= 'z') {
                c = static_cast<char>(c - 'a' + 'A');
            }
            fileStem += c;
            capitalizeNext = false;
        } else {
            capitalizeNext = true;
        }
    }
    if (fileStem.empty() || (fileStem[0] >= '0' && fileStem[0] <= '9')) {
        fileStem = "Script" + fileStem;
    }
    std::string className = fileStem;
    fs::path destination = assetsDir / fs::path(std::u8string(fileStem.begin(), fileStem.end()) +
                                                std::u8string(u8".cs"));
    for (int suffix = 1; fs::exists(destination); ++suffix) {
        className = fileStem + std::to_string(suffix);
        destination = assetsDir / fs::path(std::u8string(className.begin(), className.end()) +
                                           std::u8string(u8".cs"));
    }

    const std::string templateText =
        "using MuDX.Scripting;\n"
        "\n"
        "// MuDXEngine スクリプト: " + entity.name + "\n"
        "// Entity: このエンティティ / Input: キー入力 / Debug.Log: Consoleへ出力\n"
        "public class " + className + " : ScriptBehaviour\n"
        "{\n"
        "    public override void OnStart()\n"
        "    {\n"
        "        Debug.Log(Name + \" started\");\n"
        "    }\n"
        "\n"
        "    public override void OnUpdate(float deltaTime)\n"
        "    {\n"
        "        // 例: WASDで移動する\n"
        "        // if (Input.GetKey(KeyCode.W)) Entity.Move(0, 0, 3 * deltaTime);\n"
        "    }\n"
        "\n"
        "    public override void OnCollision(Entity other)\n"
        "    {\n"
        "        // トリガーでないコライダに当たったときに呼ばれる\n"
        "    }\n"
        "\n"
        "    public override void OnTrigger(Entity other)\n"
        "    {\n"
        "        // トリガーに触れたときに呼ばれる\n"
        "    }\n"
        "}\n";
    if (!WriteTextFile(destination.wstring(), templateText)) {
        ShowResult("Create Script Failed", "Could not write the script file.");
        return;
    }
    Engine::ScriptComponent script;
    script.scriptPath = WideToUtf8(fs::relative(destination, fs::path(GetProjectDirectory()), error)
                                       .generic_wstring());
    entity.script = script;
    Core::LogInfo("Editor: script created");
    OpenScriptFile(script.scriptPath);
}

void EditorScene::OpenScriptFile(const std::string& relativePath) {
    const std::filesystem::path path =
        std::filesystem::path(GetProjectDirectory()) /
        std::filesystem::path(std::u8string(relativePath.begin(), relativePath.end()));
    const auto result = reinterpret_cast<std::intptr_t>(
        ShellExecuteW(nullptr, L"open", path.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (result <= 32) {
        // 拡張子に関連付けがない環境ではメモ帳で開く。
        ShellExecuteW(nullptr, L"open", L"notepad.exe", path.wstring().c_str(), nullptr,
                      SW_SHOWNORMAL);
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
    ImGui::DockBuilderDockWindow("Scene", centerId);
    ImGui::DockBuilderDockWindow("Game", centerId);
    ImGui::DockBuilderDockWindow("Project", projectId);
    ImGui::DockBuilderDockWindow("Console", consoleId);
    ImGui::DockBuilderDockWindow("Scene Stats", consoleId);
    ImGui::DockBuilderDockWindow("Asset References", consoleId);
    ImGui::DockBuilderDockWindow("Undo History", consoleId);
    ImGui::DockBuilderDockWindow("Help", consoleId);
    ImGui::DockBuilderFinish(dockspaceId);
}

void EditorScene::DrawGizmo() {
    if (m_viewportWidth <= 0.0f || m_viewportHeight <= 0.0f) {
        m_gizmoDragging = false;
        return;
    }
    // 変換を直接適用する対象（親子同時選択では子を除く）。
    const std::vector<std::uint32_t> roots = SelectionRoots();
    if (roots.empty()) {
        m_gizmoDragging = false;
        return;
    }
    Engine::Entity* primary = m_scene.FindEntity(PrimarySelectedId());
    if (!primary) {
        m_gizmoDragging = false;
        return;
    }
    // UI要素はTransformで配置しないためギズモを出さない
    // （Sceneビュー上でドラッグして offset を変える）。
    if (primary->uiElement) {
        m_gizmoDragging = false;
        return;
    }

    const float aspect = m_viewportWidth / m_viewportHeight;
    // ギズモはSceneビューのエディタカメラで出す（表示と一致させる）。
    Core::Mat4 view;
    Core::Mat4 projection;
    bool orthographic = false;
    GetViewportViewProjection(aspect, view, projection, orthographic);

    // ピボット行列を作る。単一選択では対象のワールド行列そのもの、
    // 複数選択では選択全体の中心に置く（回転は主選択の向き、拡縮は1）。
    const auto buildPivot = [this, &roots, primary]() {
        if (roots.size() == 1) {
            return m_scene.GetWorldMatrix(*primary);
        }
        std::vector<Core::Vec3> positions;
        positions.reserve(roots.size());
        for (std::uint32_t id : roots) {
            if (const Engine::Entity* entity = m_scene.FindEntity(id)) {
                const Core::Mat4 world = m_scene.GetWorldMatrix(*entity);
                positions.push_back({world.m[3][0], world.m[3][1], world.m[3][2]});
            }
        }
        const Core::Vec3 center = ComputePivotCenter(positions);
        Core::Vec3 primaryPos{};
        Core::Vec3 primaryRot{};
        Core::Vec3 primaryScale{};
        Core::Mat4DecomposeTRS(m_scene.GetWorldMatrix(*primary), primaryPos, primaryRot,
                               primaryScale);
        return Core::Mat4ComposeTRS(center, primaryRot, {1.0f, 1.0f, 1.0f});
    };

    // ドラッグ中に対象が変わったら、現在の状態からドラッグをやり直す。
    if (m_gizmoDragging) {
        bool sameTargets = m_gizmoStartWorlds.size() == roots.size();
        for (std::size_t i = 0; sameTargets && i < roots.size(); ++i) {
            sameTargets = m_gizmoStartWorlds[i].first == roots[i];
        }
        if (!sameTargets) {
            m_gizmoDragging = false;
        }
    }

    // ドラッグ開始フレームでも差分を落とさないよう、操作前のピボットを控えておく。
    Core::Mat4 pivotBeforeDrag = m_gizmoPivotCurrent;
    if (!m_gizmoDragging) {
        pivotBeforeDrag = buildPivot();
        m_gizmoPivotCurrent = pivotBeforeDrag;
    }

    ImGuizmo::SetOrthographic(orthographic);
    ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
    ImGuizmo::SetRect(m_viewportPosX, m_viewportPosY, m_viewportWidth, m_viewportHeight);
    // 軸ギズモの範囲内では変換ギズモを掴ませない（軸クリックと競合するため。
    // ホバー登録より先にクリックが届く場合でも掴まないよう矩形で判定する）。
    ImGuizmo::Enable(!IsMouseOverAxisGizmo());

    const ImGuizmo::OPERATION operation =
        m_gizmoOperation == 1 ? ImGuizmo::ROTATE
                              : (m_gizmoOperation == 2 ? ImGuizmo::SCALE : ImGuizmo::TRANSLATE);
    const ImGuizmo::MODE mode = m_gizmoLocal ? ImGuizmo::LOCAL : ImGuizmo::WORLD;

    // ImGuizmoは本エンジンと同じ行優先・行ベクトル規約のため、行列をそのまま渡せる。
    ImGuizmo::Manipulate(&view.m[0][0], &projection.m[0][0], operation, mode,
                         &m_gizmoPivotCurrent.m[0][0]);

    if (!ImGuizmo::IsUsing()) {
        m_gizmoDragging = false;
        return;
    }
    if (!m_gizmoDragging) {
        // ドラッグ開始: 開始時のピボットと各対象のワールド行列を保持する。
        // 以後は開始時からの差分を適用するため、スナップで丸めても
        // ドラッグの蓄積が失われず、親子同時選択でも二重に動かない。
        m_gizmoDragging = true;
        m_gizmoPivotStart = pivotBeforeDrag;
        m_gizmoStartWorlds.clear();
        for (std::uint32_t id : roots) {
            if (const Engine::Entity* entity = m_scene.FindEntity(id)) {
                m_gizmoStartWorlds.emplace_back(id, m_scene.GetWorldMatrix(*entity));
            }
        }
    }

    // スナップ（有効化チェック、またはCtrl押下中）。
    const bool snapActive = m_snapEnabled || IsEditorKeyDown(Platform::Key::LeftControl) ||
                            IsEditorKeyDown(Platform::Key::RightControl);
    const Core::Mat4 pivotApplied =
        snapActive ? SnapPivotMatrix(m_gizmoPivotStart, m_gizmoPivotCurrent,
                                     static_cast<GizmoSnapOperation>(m_gizmoOperation),
                                     m_snapMove, m_snapRotateDegrees, m_snapScale)
                   : m_gizmoPivotCurrent;
    const Core::Mat4 delta = ComputeGroupDelta(m_gizmoPivotStart, pivotApplied);

    for (const auto& [id, startWorld] : m_gizmoStartWorlds) {
        Engine::Entity* entity = m_scene.FindEntity(id);
        if (!entity) {
            continue;
        }
        // ワールド行列の変更をローカルTransformへ戻す。
        const Core::Mat4 world = ApplyGroupDelta(startWorld, delta);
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
            if (ImGui::MenuItem("New Project...")) {
                RequestAction(PendingAction::NewProject);
            }
            ItemTipWithReason(m_playing, kTipMenuNewProject, kTipPlayFileReason);
            if (ImGui::MenuItem("Open Project...")) {
                RequestAction(PendingAction::OpenProject);
            }
            ItemTipWithReason(m_playing, kTipMenuOpenProject, kTipPlayFileReason);
            DrawRecentProjectsMenu();
            if (!m_projectPath.empty() && ImGui::MenuItem("Project Settings...")) {
                m_settingsName = m_projectSettings.name;
                m_settingsWidth = m_projectSettings.windowWidth;
                m_settingsHeight = m_projectSettings.windowHeight;
                m_settingsMsaaSamples = m_projectSettings.msaaSamples;
                m_settingsStartScene = m_projectSettings.startScene;
                m_settingsAutosaveEnabled = m_projectSettings.autosaveEnabled;
                m_settingsAutosaveIntervalMinutes =
                    m_projectSettings.autosaveIntervalMinutes;
                m_projectSettingsRequested = true;
            }
            if (!m_projectPath.empty()) {
                ItemTipWithReason(m_playing, kTipMenuProjectSettings, kTipPlayFileReason);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("New Scene")) {
                RequestAction(PendingAction::NewScene);
            }
            ItemTipWithReason(m_playing, kTipMenuNewScene, kTipPlayFileReason);
            if (ImGui::MenuItem("Open Scene...")) {
                RequestAction(PendingAction::OpenSceneDialog);
            }
            ItemTipWithReason(m_playing, kTipMenuOpenScene, kTipPlayFileReason);
            DrawRecentScenesMenu();
            const std::string saveShortcut = m_shortcuts.ShortcutLabel("save_scene");
            if (ImGui::MenuItem("Save Scene",
                                saveShortcut.empty() ? nullptr : saveShortcut.c_str())) {
                SaveScene(false);
            }
            ItemTipWithReason(m_playing, kTipMenuSaveScene, kTipPlayFileReason);
            if (ImGui::MenuItem("Save Scene As...")) {
                SaveScene(true);
            }
            ItemTipWithReason(m_playing, kTipMenuSaveSceneAs, kTipPlayFileReason);
            if (!m_projectPath.empty()) {
                if (ImGui::MenuItem("Set Current Scene as Start Scene")) {
                    namespace fs = std::filesystem;
                    std::string relativeUtf8;
                    // プレハブ（.prefab.json）は開始シーンにできない。
                    if (!m_scenePath.empty() &&
                        TryMakeProjectRelativePath(fs::path(m_scenePath),
                                                   fs::path(GetProjectDirectory()),
                                                   relativeUtf8) &&
                        ClassifyAssetPath(relativeUtf8) == AssetKind::Scene) {
                        m_projectSettings.startScene = relativeUtf8;
                        if (Engine::SaveProjectSettings(fs::path(m_projectPath),
                                                        m_projectSettings)) {
                            Core::LogInfo("Editor: start scene set to " +
                                          m_projectSettings.startScene);
                        }
                    } else {
                        ShowResult("Set Start Scene Failed",
                                   "Save the scene inside the project folder first.");
                    }
                }
                ItemTipWithReason(m_playing, kTipMenuSetStartScene, kTipPlayFileReason);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Build Game...")) {
                BuildGame();
            }
            ItemTipWithReason(m_playing, kTipMenuBuildGame, kTipPlayFileReason);
            ImGui::EndDisabled();
            ImGui::Separator();
            if (ImGui::MenuItem("Exit")) {
                m_engine->RequestExit();
            }
            ItemTip(kTipMenuExit);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit")) {
            // メニューのショートカット表記は現在の割り当てに追随させる。
            const auto menuShortcut = [this](const char* commandId) {
                const std::string label = m_shortcuts.ShortcutLabel(commandId);
                return label;
            };
            const std::string undoShortcut = menuShortcut("undo");
            const std::string redoShortcut = menuShortcut("redo");
            const std::string duplicateShortcut = menuShortcut("duplicate");
            const std::string deleteShortcut = menuShortcut("delete_selection");
            const std::string frameShortcut = menuShortcut("frame_selected");
            const std::string playShortcut = menuShortcut("play_toggle");
            const std::string pauseShortcut = menuShortcut("toggle_pause");
            const std::string stepShortcut = menuShortcut("step_frame");
            const auto labelOrNull = [](const std::string& label) {
                return label.empty() ? nullptr : label.c_str();
            };
            ImGui::BeginDisabled(m_playing);
            if (ImGui::MenuItem("Undo", labelOrNull(undoShortcut), false,
                                m_undoHistory.CanUndo())) {
                Undo();
            }
            ItemTipWithReason(m_playing, kTipMenuUndo, kTipPlayEditReason);
            if (ImGui::MenuItem("Redo", labelOrNull(redoShortcut), false,
                                m_undoHistory.CanRedo())) {
                Redo();
            }
            ItemTipWithReason(m_playing, kTipMenuRedo, kTipPlayEditReason);
            ImGui::Separator();
            if (ImGui::MenuItem("Duplicate", labelOrNull(duplicateShortcut), false,
                                !m_selectedIds.empty())) {
                DuplicateSelected();
            }
            ItemTipWithReason(m_playing, kTipMenuDuplicate, kTipPlayEditReason);
            if (ImGui::MenuItem("Delete", labelOrNull(deleteShortcut), false,
                                !m_selectedIds.empty())) {
                DeleteSelection();
            }
            ItemTipWithReason(m_playing, kTipMenuDelete, kTipPlayEditReason);
            if (ImGui::MenuItem("Frame Selected", labelOrNull(frameShortcut), false,
                                !m_selectedIds.empty())) {
                FocusSelected();
            }
            ItemTipWithReason(m_playing, kTipMenuFrameSelected, kTipPlayEditReason);
            ImGui::Separator();
            // 整列・等間隔配置（選択ルート数で有効/無効が決まる）。
            const std::size_t alignRootCount = SelectionRoots().size();
            const auto alignMenuItem = [this, alignRootCount](const char* label, AlignAxis axis,
                                                              AlignMode mode,
                                                              const char* tooltip) {
                const bool enabled = !m_playing && alignRootCount >= 2;
                if (ImGui::MenuItem(label, nullptr, false, enabled)) {
                    AlignSelection(axis, mode);
                }
                ItemTipWithReason(!enabled, tooltip,
                                  m_playing ? kTipPlayEditReason : kTipAlignNeedTwoReason);
            };
            if (ImGui::BeginMenu("Align")) {
                alignMenuItem("X Min", AlignAxis::X, AlignMode::Min, kTipAlignMin);
                alignMenuItem("X Center", AlignAxis::X, AlignMode::Center, kTipAlignCenter);
                alignMenuItem("X Max", AlignAxis::X, AlignMode::Max, kTipAlignMax);
                ImGui::Separator();
                alignMenuItem("Y Min", AlignAxis::Y, AlignMode::Min, kTipAlignMin);
                alignMenuItem("Y Center", AlignAxis::Y, AlignMode::Center, kTipAlignCenter);
                alignMenuItem("Y Max", AlignAxis::Y, AlignMode::Max, kTipAlignMax);
                ImGui::Separator();
                alignMenuItem("Z Min", AlignAxis::Z, AlignMode::Min, kTipAlignMin);
                alignMenuItem("Z Center", AlignAxis::Z, AlignMode::Center, kTipAlignCenter);
                alignMenuItem("Z Max", AlignAxis::Z, AlignMode::Max, kTipAlignMax);
                ImGui::EndMenu();
            }
            ItemTip(kTipMenuAlign);
            if (ImGui::BeginMenu("Distribute")) {
                const auto distributeMenuItem = [this, alignRootCount](const char* label,
                                                                       AlignAxis axis) {
                    const bool enabled = !m_playing && alignRootCount >= 3;
                    if (ImGui::MenuItem(label, nullptr, false, enabled)) {
                        DistributeSelection(axis);
                    }
                    ItemTipWithReason(!enabled, kTipDistributeAxis,
                                      m_playing ? kTipPlayEditReason
                                                : kTipDistributeNeedThreeReason);
                };
                distributeMenuItem("X", AlignAxis::X);
                distributeMenuItem("Y", AlignAxis::Y);
                distributeMenuItem("Z", AlignAxis::Z);
                ImGui::EndMenu();
            }
            ItemTip(kTipMenuDistribute);
            ImGui::EndDisabled();
            ImGui::Separator();
            // Play制御はPlay中のみ有効（一時停止とコマ送り）。
            if (ImGui::MenuItem(m_playing ? "Stop" : "Play", labelOrNull(playShortcut))) {
                if (m_playing) {
                    StopPlay();
                } else {
                    StartPlay();
                }
            }
            ItemTip(kTipMenuPlayStop);
            if (ImGui::MenuItem(m_paused ? "Resume" : "Pause", labelOrNull(pauseShortcut),
                                false, m_playing)) {
                SetPlayPaused(!m_paused);
            }
            ItemTip(kTipMenuPauseResume);
            if (ImGui::MenuItem("Step One Frame", labelOrNull(stepShortcut), false,
                                m_playing)) {
                RequestStepFrame();
            }
            ItemTip(kTipMenuStepFrame);
            ImGui::Separator();
            if (ImGui::MenuItem("Shortcuts...")) {
                m_showShortcuts = true;
            }
            ItemTip(kTipMenuShortcuts);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            // 軸方向ビューと投影切り替え（Play中・2D表示中は無効）。
            const auto viewShortcut = [this](const char* commandId) {
                return m_shortcuts.ShortcutLabel(commandId);
            };
            const auto viewLabelOrNull = [](const std::string& label) {
                return label.empty() ? nullptr : label.c_str();
            };
            const std::string frontShortcut = viewShortcut("view_front");
            const std::string backShortcut = viewShortcut("view_back");
            const std::string rightShortcut = viewShortcut("view_right");
            const std::string leftShortcut = viewShortcut("view_left");
            const std::string topShortcut = viewShortcut("view_top");
            const std::string bottomShortcut = viewShortcut("view_bottom");
            const std::string projectionShortcut = viewShortcut("view_toggle_projection");
            ImGui::BeginDisabled(m_playing || m_viewport2D);
            if (ImGui::MenuItem("Front", viewLabelOrNull(frontShortcut),
                                m_currentAxisView == AxisView::Front)) {
                GoToAxisView(AxisView::Front);
            }
            ItemTipWithReason(m_playing || m_viewport2D, kTipMenuAxisView,
                              m_playing ? kTipPlayViewReason : kTipView2dReason);
            if (ImGui::MenuItem("Back", viewLabelOrNull(backShortcut),
                                m_currentAxisView == AxisView::Back)) {
                GoToAxisView(AxisView::Back);
            }
            ItemTipWithReason(m_playing || m_viewport2D, kTipMenuAxisView,
                              m_playing ? kTipPlayViewReason : kTipView2dReason);
            if (ImGui::MenuItem("Right", viewLabelOrNull(rightShortcut),
                                m_currentAxisView == AxisView::Right)) {
                GoToAxisView(AxisView::Right);
            }
            ItemTipWithReason(m_playing || m_viewport2D, kTipMenuAxisView,
                              m_playing ? kTipPlayViewReason : kTipView2dReason);
            if (ImGui::MenuItem("Left", viewLabelOrNull(leftShortcut),
                                m_currentAxisView == AxisView::Left)) {
                GoToAxisView(AxisView::Left);
            }
            ItemTipWithReason(m_playing || m_viewport2D, kTipMenuAxisView,
                              m_playing ? kTipPlayViewReason : kTipView2dReason);
            if (ImGui::MenuItem("Top", viewLabelOrNull(topShortcut),
                                m_currentAxisView == AxisView::Top)) {
                GoToAxisView(AxisView::Top);
            }
            ItemTipWithReason(m_playing || m_viewport2D, kTipMenuAxisView,
                              m_playing ? kTipPlayViewReason : kTipView2dReason);
            if (ImGui::MenuItem("Bottom", viewLabelOrNull(bottomShortcut),
                                m_currentAxisView == AxisView::Bottom)) {
                GoToAxisView(AxisView::Bottom);
            }
            ItemTipWithReason(m_playing || m_viewport2D, kTipMenuAxisView,
                              m_playing ? kTipPlayViewReason : kTipView2dReason);
            ImGui::Separator();
            if (ImGui::MenuItem("Perspective", viewLabelOrNull(projectionShortcut),
                                !m_editorOrtho)) {
                if (m_editorOrtho) {
                    ToggleEditorProjection();
                }
            }
            ItemTipWithReason(m_playing || m_viewport2D, kTipMenuPerspective,
                              m_playing ? kTipPlayViewReason : kTipView2dReason);
            if (ImGui::MenuItem("Orthographic", viewLabelOrNull(projectionShortcut),
                                m_editorOrtho)) {
                if (!m_editorOrtho) {
                    ToggleEditorProjection();
                }
            }
            ItemTipWithReason(m_playing || m_viewport2D, kTipMenuOrthographic,
                              m_playing ? kTipPlayViewReason : kTipView2dReason);
            ImGui::EndDisabled();
            ImGui::Separator();
            if (ImGui::MenuItem("Scene", nullptr, m_showSceneView)) {
                m_showSceneView = !m_showSceneView;
            }
            ItemTip(kTipMenuShowScene);
            if (ImGui::MenuItem("Game", nullptr, m_showGameView)) {
                m_showGameView = !m_showGameView;
                if (m_showGameView) {
                    m_gameFocusRequested = true;
                }
            }
            ItemTip(kTipMenuShowGame);
            if (ImGui::MenuItem("Scene Stats", nullptr, m_showSceneStats)) {
                m_showSceneStats = !m_showSceneStats;
            }
            ItemTip(kTipMenuShowSceneStats);
            if (ImGui::MenuItem("Asset References", nullptr, m_showAssetReferences)) {
                m_showAssetReferences = !m_showAssetReferences;
            }
            ItemTip(kTipMenuShowAssetReferences);
            if (ImGui::MenuItem("Undo History", nullptr, m_showUndoHistory)) {
                m_showUndoHistory = !m_showUndoHistory;
            }
            ItemTip(kTipMenuShowUndoHistory);
            // マルチビューポート（パネルをメインウィンドウ外へ出せる）。
            // ImGui初期化時に決まるため、切替は次回起動から反映される。
            if (ImGui::MenuItem("Multi-Viewport", nullptr, m_multiViewportSetting)) {
                m_multiViewportSetting = !m_multiViewportSetting;
                SaveEditorSettings();
                Core::LogInfo(m_multiViewportSetting
                                  ? "Editor: multi-viewport enabled (restart to apply)"
                                  : "Editor: multi-viewport disabled (restart to apply)");
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                ImGui::SetTooltip("%s%s", kTipMenuMultiViewport,
                                  m_multiViewportSetting == m_multiViewportEnabled
                                      ? ""
                                      : "\n変更を反映するにはエディタを再起動してください。");
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Help")) {
            if (ImGui::MenuItem("Help Window", nullptr, m_showHelp)) {
                m_showHelp = !m_showHelp;
            }
            ItemTip(kTipMenuHelpWindow);
            if (ImGui::MenuItem("Shortcuts...")) {
                m_showShortcuts = true;
            }
            ItemTip(kTipMenuShortcuts);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (m_playing) {
            if (ImGui::Button("Stop")) {
                StopPlay();
            }
            ItemTip(kTipToolbarStop);
            // 一時停止の切り替え（ショートカットでも可）。一時停止中は強調表示する。
            // クリックで m_paused が反転するため、Push/Pop の判定は描画前の値で揃える。
            const bool pauseHighlighted = m_paused;
            if (pauseHighlighted) {
                ImGui::PushStyleColor(ImGuiCol_Button, {0.85f, 0.60f, 0.20f, 1.0f});
            }
            if (ImGui::Button(m_paused ? "Resume" : "Pause")) {
                SetPlayPaused(!m_paused);
            }
            if (pauseHighlighted) {
                ImGui::PopStyleColor();
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                const std::string pauseShortcut = m_shortcuts.ShortcutLabel("toggle_pause");
                if (pauseShortcut.empty()) {
                    ImGui::SetTooltip("%s", kTipToolbarPause);
                } else {
                    ImGui::SetTooltip("%s (%s)", kTipToolbarPause,
                                      pauseShortcut.c_str());
                }
            }
            // コマ送り。押し続けると連続で進む（再生中に押すと一時停止して進む）。
            ImGui::Button("Step");
            if (ImGui::IsItemActive()) {
                RequestStepFrame();
            }
            ItemTip(kTipToolbarStep);
            // 時間倍率。固定ステップの蓄積とアニメーション進行に掛かる。
            ImGui::SetNextItemWidth(90.0f);
            if (SliderFloatField("Speed", &m_timeScale, 0.1f, 2.0f, "%.2fx")) {
                m_engine->SetTimeScale(m_timeScale);
            }
            NumericItemTip(kTipToolbarSpeed);
            if (m_paused) {
                ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f}, "Paused");
            } else {
                ImGui::TextColored({0.4f, 1.0f, 0.5f, 1.0f}, "Playing");
            }
            ImGui::Separator();
            // Play中もSceneビューでギズモの値を試せるよう、ツール切替と
            // スナップを出す（W/E/RキーはSceneビュー上でのみ効く）。
            const auto playToolButton = [this](const char* label, int operation,
                                               const char* tooltip) {
                const bool active = m_gizmoOperation == operation;
                if (active) {
                    ImGui::PushStyleColor(ImGuiCol_Button, {0.25f, 0.45f, 0.85f, 1.0f});
                }
                if (ImGui::Button(label)) {
                    m_gizmoOperation = operation;
                }
                ItemTip(tooltip);
                if (active) {
                    ImGui::PopStyleColor();
                }
            };
            playToolButton("Move", 0, kTipGizmoMove);
            playToolButton("Rotate", 1, kTipGizmoRotate);
            playToolButton("Scale", 2, kTipGizmoScale);
            ImGui::Checkbox("Local", &m_gizmoLocal);
            ItemTip(kTipGizmoLocal);
            ImGui::Checkbox("Snap", &m_snapEnabled);
            ItemTip(kTipSnapEnabled);
            if (!m_selectedIds.empty()) {
                ImGui::Separator();
                ImGui::TextDisabled("%zu selected", m_selectedIds.size());
            }
        } else {
            if (ImGui::Button("Play")) {
                StartPlay();
            }
            ItemTip(kTipToolbarPlay);
            ImGui::Separator();
            const auto toolButton = [this](const char* label, int operation,
                                           const char* tooltip) {
                const bool active = m_gizmoOperation == operation;
                if (active) {
                    ImGui::PushStyleColor(ImGuiCol_Button, {0.25f, 0.45f, 0.85f, 1.0f});
                }
                if (ImGui::Button(label)) {
                    m_gizmoOperation = operation;
                }
                ItemTip(tooltip);
                if (active) {
                    ImGui::PopStyleColor();
                }
            };
            // ボタン表記も現在の割り当てに追随させる（未割り当てはキー表記なし）。
            const auto toolLabel = [this](const char* name, const char* commandId) {
                const std::string shortcut = m_shortcuts.ShortcutLabel(commandId);
                return shortcut.empty() ? std::string(name)
                                        : std::string(name) + " (" + shortcut + ")";
            };
            const std::string moveLabel = toolLabel("Move", "gizmo_move");
            const std::string rotateLabel = toolLabel("Rotate", "gizmo_rotate");
            const std::string scaleLabel = toolLabel("Scale", "gizmo_scale");
            toolButton(moveLabel.c_str(), 0, kTipGizmoMove);
            toolButton(rotateLabel.c_str(), 1, kTipGizmoRotate);
            toolButton(scaleLabel.c_str(), 2, kTipGizmoScale);
            ImGui::Checkbox("Local", &m_gizmoLocal);
            ItemTip(kTipGizmoLocal);
            ImGui::Separator();
            // スナップ設定（Ctrl押下中も一時的に有効になる）。
            ImGui::Checkbox("Snap", &m_snapEnabled);
            ItemTip(kTipSnapEnabled);
            ImGui::SetNextItemWidth(56.0f);
            DragFloatFieldFormatted("Move##SnapMove", &m_snapMove, 0.01f, 0.01f, 10.0f, "%.2f");
            NumericItemTip(kTipSnapMove);
            ImGui::SetNextItemWidth(56.0f);
            DragFloatFieldFormatted("Rot##SnapRotate", &m_snapRotateDegrees, 0.5f, 1.0f, 180.0f, "%.0f");
            NumericItemTip(kTipSnapRotate);
            ImGui::SetNextItemWidth(56.0f);
            DragFloatFieldFormatted("Scale##SnapScale", &m_snapScale, 0.01f, 0.01f, 10.0f, "%.2f");
            NumericItemTip(kTipSnapScale);
            ImGui::Separator();
            // 整列・等間隔配置。複数選択時だけ使えるポップアップを開く。
            const std::size_t toolbarRootCount = SelectionRoots().size();
            const bool alignToolbarDisabled = m_playing || toolbarRootCount < 2;
            ImGui::BeginDisabled(alignToolbarDisabled);
            if (ImGui::Button("Align")) {
                ImGui::OpenPopup("AlignPopup");
            }
            ImGui::EndDisabled();
            ItemTipWithReason(alignToolbarDisabled, kTipToolbarAlign,
                              m_playing ? kTipPlayEditReason : kTipAlignNeedTwoReason);
            if (ImGui::BeginPopup("AlignPopup")) {
                const auto alignButton = [this](const char* label, AlignAxis axis,
                                                AlignMode mode, const char* tooltip) {
                    ImGui::BeginDisabled(m_playing);
                    if (ImGui::Button(label)) {
                        AlignSelection(axis, mode);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndDisabled();
                    ItemTipWithReason(m_playing, tooltip, kTipPlayEditReason);
                };
                const auto distributeButton = [this, toolbarRootCount](const char* label,
                                                                        AlignAxis axis) {
                    ImGui::BeginDisabled(m_playing || toolbarRootCount < 3);
                    if (ImGui::Button(label)) {
                        DistributeSelection(axis);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndDisabled();
                    ItemTipWithReason(m_playing || toolbarRootCount < 3, kTipDistributeAxis,
                                      m_playing ? kTipPlayEditReason
                                                : kTipDistributeNeedThreeReason);
                };
                if (ImGui::BeginTable("AlignTable", 5)) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("Axis");
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("Min");
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("Center");
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("Max");
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("Distribute");
                    const struct {
                        const char* name;
                        AlignAxis axis;
                    } rows[] = {{"X", AlignAxis::X}, {"Y", AlignAxis::Y}, {"Z", AlignAxis::Z}};
                    for (const auto& row : rows) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("%s", row.name);
                        ImGui::TableNextColumn();
                        alignButton((std::string("Min##") + row.name).c_str(), row.axis,
                                    AlignMode::Min, kTipAlignMin);
                        ImGui::TableNextColumn();
                        alignButton((std::string("Center##") + row.name).c_str(), row.axis,
                                    AlignMode::Center, kTipAlignCenter);
                        ImGui::TableNextColumn();
                        alignButton((std::string("Max##") + row.name).c_str(), row.axis,
                                    AlignMode::Max, kTipAlignMax);
                        ImGui::TableNextColumn();
                        distributeButton((std::string("Distribute##") + row.name).c_str(),
                                         row.axis);
                    }
                    ImGui::EndTable();
                }
                ImGui::EndPopup();
            }
            if (!m_selectedIds.empty()) {
                ImGui::Separator();
                ImGui::TextDisabled("%zu selected", m_selectedIds.size());
            }
            // 自動保存の状態（復旧ファイルへ書き出した時刻）。
            if (!m_autosaveStatusText.empty()) {
                ImGui::Separator();
                ImGui::TextDisabled("%s", m_autosaveStatusText.c_str());
            }
        }
        ImGui::EndMainMenuBar();
    }
}

void EditorScene::DrawHierarchyNode(
    Engine::Entity& rootEntity, const HierarchyFilterResult& filter,
    const std::unordered_map<std::uint32_t, std::vector<std::uint32_t>>& childrenById,
    const std::unordered_map<std::uint32_t, Engine::Entity*>& entityById) {
    if (!filter.IsVisible(rootEntity.id)) {
        return;
    }
    // 深い階層でも呼び出しスタックを使い切らないよう、再帰ではなく
    // 明示スタックで辿る。辿り中のID集合で循環した親子関係も打ち切る。
    struct Frame {
        std::uint32_t id = 0;
        std::vector<std::uint32_t> childIds; // 表示対象の子（格納順）
        std::size_t nextChild = 0;
        bool entered = false;
        bool open = false;
    };
    std::vector<Frame> stack;
    stack.push_back(Frame{rootEntity.id});
    std::unordered_set<std::uint32_t> onStack;
    while (!stack.empty()) {
        Frame& frame = stack.back();
        if (!frame.entered) {
            frame.entered = true;
            const auto entityIt = entityById.find(frame.id);
            Engine::Entity* entityPtr =
                entityIt != entityById.end() ? entityIt->second : nullptr;
            if (!entityPtr || !filter.IsVisible(frame.id) ||
                !onStack.insert(frame.id).second) {
                // 削除済み・非表示・循環の再訪は描かずに打ち切る
                // （PushID 前のため後始末は不要）。
                stack.pop_back();
                continue;
            }
            Engine::Entity& entity = *entityPtr;
            // Shift範囲選択の判定に使う表示順を記録する（判定には前フレームの完全な順序を使う）。
            m_hierarchyDisplayOrderBuilding.push_back(entity.id);
            // 子一覧はパネル側で作った対応表から引く（行ごとに全件走査しない）。
            const auto childrenIt = childrenById.find(entity.id);
            if (childrenIt != childrenById.end()) {
                frame.childIds = childrenIt->second;
            }
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                                       ImGuiTreeNodeFlags_SpanAvailWidth;
            if (IsSelected(entity.id)) {
                flags |= ImGuiTreeNodeFlags_Selected;
            }
            if (frame.childIds.empty()) {
                flags |= ImGuiTreeNodeFlags_Leaf;
            }

            ImGui::PushID(static_cast<int>(entity.id));
            if (filter.ShouldExpand(entity.id)) {
                // 検索中は一致した子孫が見えるよう祖先を強制展開する（保持している開閉は変えない）。
                ImGui::SetNextItemOpen(true, ImGuiCond_Always);
            } else {
                ImGui::SetNextItemOpen(m_hierarchyOpenIds.find(entity.id) != m_hierarchyOpenIds.end(),
                                       ImGuiCond_Always);
            }
            // プレハブインスタンスのルートは名前を青緑色にして見分けられるようにする。
            const bool isPrefabRoot = !entity.prefabPath.empty();
            if (isPrefabRoot) {
                ImGui::PushStyleColor(ImGuiCol_Text, AssetKindColor(AssetKind::Prefab));
            }
            const bool open = ImGui::TreeNodeEx(entity.name.c_str(), flags);
            if (isPrefabRoot) {
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                    ImGui::SetTooltip("Prefab: %s", entity.prefabPath.c_str());
                }
            }
            frame.open = open;
            const bool toggledOpen = !filter.filtering && ImGui::IsItemToggledOpen();
            if (toggledOpen) {
                if (open) {
                    m_hierarchyOpenIds.insert(entity.id);
                } else {
                    m_hierarchyOpenIds.erase(entity.id);
                }
            }
            // 開閉矢印のクリックでは選択を変えない（開閉だけを行う）。
            if (!toggledOpen && ImGui::IsItemClicked()) {
                // 通常クリックは単一選択、Ctrl+クリックは追加/解除、
                // Shift+クリックはアンカーからの範囲選択（表示順）。
                const ImGuiIO& io = ImGui::GetIO();
                if (io.KeyShift && m_selectionAnchorId != 0) {
                    m_hierarchyPendingCollapseId = 0;
                    m_selectedIds =
                        ComputeRangeSelection(m_hierarchyDisplayOrder, m_selectionAnchorId, entity.id);
                } else if (io.KeyCtrl) {
                    m_hierarchyPendingCollapseId = 0;
                    ToggleSelection(entity.id);
                    m_selectionAnchorId = entity.id;
                } else if (!m_playing && !filter.filtering && IsSelected(entity.id) &&
                           m_selectedIds.size() > 1) {
                    // 選択済み行の押下では単一化を保留する。押下時点で畳むと
                    // 複数選択ドラッグが成立しないため、ドラッグ開始で破棄し、
                    // ドラッグせず離したら単一化する（Unity方式）。
                    m_hierarchyPendingCollapseId = entity.id;
                } else {
                    m_hierarchyPendingCollapseId = 0;
                    SetSingleSelection(entity.id);
                    m_selectionAnchorId = entity.id;
                }
            }
            // 行のドラッグで並び替え・親子付け替えができる（Play中と検索中は無効）。
            // 選択中の行を掴むと選択全体を、選択外の行を掴むとその行だけを動かす。
            if (!m_playing && !filter.filtering && ImGui::BeginDragDropSource()) {
                const std::uint32_t payloadId = entity.id;
                ImGui::SetDragDropPayload("MUDX_ENTITY", &payloadId, sizeof(payloadId));
                m_hierarchyPendingCollapseId = 0; // ドラッグ開始で単一化の保留を破棄する
                if (!IsSelected(entity.id)) {
                    SetSingleSelection(entity.id);
                    m_selectionAnchorId = entity.id;
                }
                ImGui::Text("%s", entity.name.c_str());
                if (m_hierarchyDragIds.size() > 1) {
                    ImGui::TextDisabled("(+%zu more)", m_hierarchyDragIds.size() - 1);
                }
                ImGui::EndDragDropSource();
            }
            // 保留中の単一化は、ドラッグせずに左ボタンを離したら実行する。
            if (m_hierarchyPendingCollapseId == entity.id &&
                ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                SetSingleSelection(entity.id);
                m_selectionAnchorId = entity.id;
                m_hierarchyPendingCollapseId = 0;
            }
            if (ImGui::BeginPopupContextItem("EntityContext")) {
                // 右クリック対象が選択に含まれていれば選択全体を、含まれていなければ
                // その対象だけを選択して操作対象にする（Unity風）。
                if (!IsSelected(entity.id)) {
                    SetSingleSelection(entity.id);
                    m_selectionAnchorId = entity.id;
                }
                if (m_playing) {
                    ImGui::TextDisabled("Structural changes are disabled during Play.");
                }
                ImGui::BeginDisabled(m_playing);
                if (ImGui::BeginMenu("Create Child")) {
                    DrawCreateEntityMenuItems(entity.id);
                    ImGui::EndMenu();
                }
                if (ImGui::MenuItem("Duplicate")) {
                    m_pendingDuplicateIds = SelectionRoots();
                }
                StructuralItemTip(m_playing, kTipHierarchyDuplicate);
                if (ImGui::MenuItem("Create Prefab")) {
                    m_pendingCreatePrefab = true;
                }
                StructuralItemTip(m_playing, kTipHierarchyCreatePrefab);
                if (ImGui::MenuItem("Delete")) {
                    m_pendingDeleteIds = SelectionRoots();
                }
                StructuralItemTip(m_playing, kTipHierarchyDeleteEntity);
                ImGui::EndDisabled();
                ImGui::EndPopup();
            }
            // プレハブをエンティティへドロップすると、その子として配置する。
            // エンティティのドラッグでは並び替え・親子付け替えを受け付ける。
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                    const std::string dropped(static_cast<const char*>(payload->Data),
                                              static_cast<std::size_t>(payload->DataSize - 1));
                    if (!m_playing && IsPrefabPath(dropped)) {
                        m_pendingInstantiatePrefabPath = dropped;
                        m_pendingInstantiatePrefabParent = entity.id;
                    }
                }
                HandleHierarchyEntityDropTarget(entity.id);
                ImGui::EndDragDropTarget();
            }
        }
        if (frame.open && frame.nextChild < frame.childIds.size()) {
            const std::uint32_t childId = frame.childIds[frame.nextChild];
            ++frame.nextChild;
            stack.push_back(Frame{childId});
            continue;
        }
        if (frame.open) {
            ImGui::TreePop();
        }
        ImGui::PopID();
        onStack.erase(frame.id);
        stack.pop_back();
    }
}

void EditorScene::UpdateHierarchyDragState() {
    m_hierarchyDragInfos.clear();
    m_hierarchyDragIds.clear();
    const ImGuiPayload* payload = ImGui::GetDragDropPayload();
    if (!payload || !payload->IsDataType("MUDX_ENTITY") ||
        payload->DataSize != static_cast<int>(sizeof(std::uint32_t))) {
        m_hierarchyDragCanceled = false;
        return;
    }
    // Escでドラッグを取り消せるようにする（取り消し中はどの行も受け付けない）。
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        m_hierarchyDragCanceled = true;
    }
    std::uint32_t sourceId = 0;
    std::memcpy(&sourceId, payload->Data, sizeof(sourceId));
    m_hierarchyDragInfos.reserve(m_scene.GetEntities().size());
    for (const Engine::Entity& entity : m_scene.GetEntities()) {
        m_hierarchyDragInfos.push_back(HierarchyDragEntityInfo{
            entity.id, entity.parentId, m_scene.FindPrefabInstanceRoot(entity.id)});
    }
    m_hierarchyDragIds = ResolveHierarchyDragIds(m_hierarchyDragInfos, sourceId, m_selectedIds);
}

void EditorScene::DrawHierarchyDropIndicator(const HierarchyDropPlan& plan,
                                             HierarchyDropZone zone) {
    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 rectMax = ImGui::GetItemRectMax();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const bool allowed = plan.verdict == HierarchyDropVerdict::Allowed;
    const ImU32 color = allowed ? ImGui::GetColorU32(ImGuiCol_DragDropTarget)
                                : IM_COL32(220, 60, 60, 255);
    if (zone == HierarchyDropZone::Child) {
        const ImU32 fill = allowed ? ImGui::GetColorU32(ImGuiCol_DragDropTarget, 0.25f)
                                   : IM_COL32(220, 60, 60, 60);
        drawList->AddRectFilled(rectMin, rectMax, fill);
        drawList->AddRect(rectMin, rectMax, color);
    } else {
        const float y = zone == HierarchyDropZone::Before ? rectMin.y : rectMax.y;
        drawList->AddLine(ImVec2(rectMin.x, y), ImVec2(rectMax.x, y), color, 2.0f);
    }
}

void EditorScene::HandleHierarchyEntityDropTarget(std::uint32_t targetId) {
    if (m_hierarchyDragCanceled) {
        return; // Escで取り消し中は受け付けない（ドロップしても何も起きない）
    }
    const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
        "MUDX_ENTITY", ImGuiDragDropFlags_AcceptBeforeDelivery |
                           ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
    if (!payload) {
        return;
    }
    // 行内のマウス位置で落とし位置（前・子・後）を決める。
    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 rectMax = ImGui::GetItemRectMax();
    const float height = std::max(1.0f, rectMax.y - rectMin.y);
    const float relativeY = (ImGui::GetMousePos().y - rectMin.y) / height;
    const HierarchyDropZone zone = ComputeHierarchyDropZone(relativeY);
    HierarchyDropPlan plan;
    if (m_playing || m_hierarchyFilterActive) {
        plan.verdict = HierarchyDropVerdict::DeniedInvalid;
    } else {
        plan = PlanHierarchyDrop(m_hierarchyDragInfos, m_hierarchyDragIds, targetId, zone);
    }
    DrawHierarchyDropIndicator(plan, zone);
    if (plan.verdict != HierarchyDropVerdict::Allowed) {
        if (m_playing) {
            ImGui::SetTooltip("Play中は構造の変更ができません。");
        } else if (m_hierarchyFilterActive) {
            ImGui::SetTooltip("検索中は並び替えができません。");
        } else {
            ImGui::SetTooltip("%s", HierarchyDropDeniedReason(plan.verdict));
        }
        return;
    }
    if (payload->IsDelivery()) {
        // 描画中のリスト変更を避けるため、移動は保留して描画後に実行する。
        m_pendingHierarchyMove = true;
        m_pendingHierarchyMoveIds = m_hierarchyDragIds;
        m_pendingHierarchyMoveParent = plan.newParentId;
        m_pendingHierarchyMoveBefore = plan.insertBeforeId;
    }
}

// エンティティが持つコンポーネントをHierarchy検索のマスクにする。
static std::uint32_t HierarchyComponentMaskOf(const Engine::Entity& entity) {
    std::uint32_t mask = 0;
    if (entity.meshRenderer) mask |= HierarchyComponentBit(HierarchyComponent::MeshRenderer);
    if (entity.spriteRenderer) mask |= HierarchyComponentBit(HierarchyComponent::SpriteRenderer);
    if (entity.textRenderer) mask |= HierarchyComponentBit(HierarchyComponent::TextRenderer);
    if (entity.light) mask |= HierarchyComponentBit(HierarchyComponent::Light);
    if (entity.camera) mask |= HierarchyComponentBit(HierarchyComponent::Camera);
    if (entity.rotator) mask |= HierarchyComponentBit(HierarchyComponent::Rotator);
    if (entity.collider) mask |= HierarchyComponentBit(HierarchyComponent::Collider);
    if (entity.rigidbody) mask |= HierarchyComponentBit(HierarchyComponent::Rigidbody);
    if (entity.script) mask |= HierarchyComponentBit(HierarchyComponent::Script);
    if (entity.audioSource) mask |= HierarchyComponentBit(HierarchyComponent::AudioSource);
    if (entity.particleEmitter) mask |= HierarchyComponentBit(HierarchyComponent::ParticleEmitter);
    if (entity.animator) mask |= HierarchyComponentBit(HierarchyComponent::Animator);
    if (entity.uiElement) mask |= HierarchyComponentBit(HierarchyComponent::UiElement);
    return mask;
}

void EditorScene::DrawHierarchyPanel() {
    ImGui::Begin("Hierarchy");
    m_hierarchyFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    m_hierarchyDisplayOrderBuilding.clear();
    UpdateHierarchyDragState();

    char sceneNameBuffer[128];
    CopyUtf8Truncated(sceneNameBuffer, sizeof(sceneNameBuffer), m_scene.name);
    ImGui::BeginDisabled(m_playing);
    if (ImGui::InputText("Scene Name", sceneNameBuffer, sizeof(sceneNameBuffer))) {
        m_scene.name = sceneNameBuffer;
    }
    StructuralItemTip(m_playing, kTipHierarchySceneName);
    ImGui::EndDisabled();

    ImGui::BeginDisabled(m_playing);
    if (ImGui::Button("+ Add Cube")) {
        Engine::Entity& entity = m_scene.CreateEntity("Cube");
        entity.meshRenderer = Engine::MeshRendererComponent{};
        SetSingleSelection(entity.id);
        m_selectionAnchorId = entity.id;
    }
    StructuralItemTip(m_playing, kTipHierarchyAddCube);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_playing || m_selectedIds.empty());
    if (ImGui::Button("Delete")) {
        DeleteSelection();
    }
    StructuralItemTip(m_playing, kTipHierarchyDelete);
    ImGui::EndDisabled();

    // 検索ボックス（部分一致、大文字小文字を区別しない）とコンポーネント条件。
    // 名前と条件の両方を満たすエンティティとその祖先だけを表示する。選択自体は
    // 絞り込みで隠れても維持する（Inspectorとギズモはそのまま使える）。
    DrawHierarchySearchControls(m_hierarchySearchBuffer, sizeof(m_hierarchySearchBuffer),
                                m_hierarchyFilters);
    HierarchySearchConditions conditions;
    conditions.nameQuery = m_hierarchySearchBuffer;
    conditions.filters = m_hierarchyFilters;
    m_hierarchyFilterActive = conditions.IsFiltering();
    HierarchyFilterResult filter;
    if (m_hierarchyFilterActive) {
        std::vector<HierarchyEntityInfo> infos;
        infos.reserve(m_scene.GetEntities().size());
        for (const Engine::Entity& entity : m_scene.GetEntities()) {
            HierarchyEntityInfo info;
            info.id = entity.id;
            info.parentId = entity.parentId;
            info.name = entity.name;
            info.componentMask = HierarchyComponentMaskOf(entity);
            info.isPrefabInstance = m_scene.FindPrefabInstanceRoot(entity.id) != 0;
            infos.push_back(info);
        }
        filter = ComputeHierarchyFilter(infos, conditions);
        ImGui::TextDisabled("%zu matches", filter.matchCount);
        // 選択中のエンティティが絞り込みで隠れている場合は、その旨を示す
        // （選択自体は維持される）。
        std::size_t hiddenSelectedCount = 0;
        for (const std::uint32_t selectedId : m_selectedIds) {
            if (!filter.IsVisible(selectedId)) {
                ++hiddenSelectedCount;
            }
        }
        if (hiddenSelectedCount > 0) {
            ImGui::TextDisabled("%zu selected hidden by filter", hiddenSelectedCount);
        }
        // 表示順と実順がずれるため、絞り込み中はドラッグ並び替えを無効にする。
        ImGui::TextDisabled("Reordering is disabled while searching.");
    }
    ImGui::Separator();

    // 描画ルートは通常のルートに加え、親が存在しないエンティティと
    // 循環した親子関係で到達できない表示対象も含める
    // （一致しても画面に出ないエンティティを作らない）。
    {
        std::vector<HierarchyEntityInfo> drawInfos;
        drawInfos.reserve(m_scene.GetEntities().size());
        // 表示対象の子一覧もここで一度だけ作る（行ごとの全件走査を避ける）。
        std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> childrenById;
        std::unordered_map<std::uint32_t, Engine::Entity*> entityById;
        childrenById.reserve(m_scene.GetEntities().size());
        entityById.reserve(m_scene.GetEntities().size());
        for (Engine::Entity& entity : m_scene.GetEntities()) {
            HierarchyEntityInfo info;
            info.id = entity.id;
            info.parentId = entity.parentId;
            drawInfos.push_back(info);
            entityById.emplace(entity.id, &entity);
            if (entity.parentId != 0 && filter.IsVisible(entity.id)) {
                childrenById[entity.parentId].push_back(entity.id);
            }
        }
        for (std::uint32_t rootId : ComputeHierarchyDrawRoots(drawInfos, filter)) {
            const auto rootIt = entityById.find(rootId);
            if (rootIt != entityById.end()) {
                DrawHierarchyNode(*rootIt->second, filter, childrenById, entityById);
            }
        }
    }
    // 削除されたエンティティの開閉記録を掃除する。
    if (m_hierarchyOpenIds.size() > m_scene.GetEntities().size()) {
        std::unordered_set<std::uint32_t> alive;
        for (const Engine::Entity& entity : m_scene.GetEntities()) {
            alive.insert(entity.id);
        }
        for (auto it = m_hierarchyOpenIds.begin(); it != m_hierarchyOpenIds.end();) {
            if (alive.find(*it) == alive.end()) {
                it = m_hierarchyOpenIds.erase(it);
            } else {
                ++it;
            }
        }
    }

    // アセットのドロップでエンティティを作成する（パネルの空き領域が受け付け範囲）。
    ImVec2 dropArea = ImGui::GetContentRegionAvail();
    dropArea.y = dropArea.y < 24.0f ? 24.0f : dropArea.y;
    // Dummy はIDを持たないため、ドロップ先のIDが矩形から導出され不安定になる。
    // ID付きの不可視ボタンで空き領域を作り、直後にドロップ先を付ける。
    ImGui::InvisibleButton("##HierarchyBackground", dropArea);
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
            const std::string dropped(static_cast<const char*>(payload->Data),
                                      static_cast<std::size_t>(payload->DataSize - 1));
            ApplyAssetDrop(dropped, true);
        }
        // エンティティのドロップはルートの末尾への移動として受け付ける。
        if (!m_hierarchyDragCanceled) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
                    "MUDX_ENTITY", ImGuiDragDropFlags_AcceptBeforeDelivery |
                                       ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
                HierarchyDropPlan plan;
                if (m_playing || filter.filtering) {
                    plan.verdict = HierarchyDropVerdict::DeniedInvalid;
                } else {
                    plan = PlanHierarchyDropToRootEnd(m_hierarchyDragInfos, m_hierarchyDragIds);
                }
                DrawHierarchyDropIndicator(plan, HierarchyDropZone::Before);
                if (plan.verdict != HierarchyDropVerdict::Allowed) {
                    if (m_playing) {
                        ImGui::SetTooltip("Play中は構造の変更ができません。");
                    } else if (filter.filtering) {
                        ImGui::SetTooltip("検索中は並び替えができません。");
                    } else {
                        ImGui::SetTooltip("%s", HierarchyDropDeniedReason(plan.verdict));
                    }
                } else if (payload->IsDelivery()) {
                    m_pendingHierarchyMove = true;
                    m_pendingHierarchyMoveIds = m_hierarchyDragIds;
                    m_pendingHierarchyMoveParent = plan.newParentId;
                    m_pendingHierarchyMoveBefore = plan.insertBeforeId;
                }
            }
        }
        ImGui::EndDragDropTarget();
    }
    // 空き領域の右クリックで作成メニューを出す（背景ボタンへのポップアップ）。
    if (ImGui::BeginPopupContextItem("HierarchyContext")) {
        if (m_playing) {
            ImGui::TextDisabled("Structural changes are disabled during Play.");
        }
        ImGui::BeginDisabled(m_playing);
        DrawCreateEntityMenuItems(0);
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
    ExecutePendingHierarchyAction();
    // 次フレームの範囲選択で使う表示順を確定する。
    m_hierarchyDisplayOrder = m_hierarchyDisplayOrderBuilding;
    ImGui::End();
}

void EditorScene::DrawCreateEntityMenuItems(std::uint32_t parentId) {
    const auto request = [&](int kind) {
        m_pendingCreateKind = kind;
        m_pendingCreateParent = parentId;
    };
    if (ImGui::MenuItem("Create Empty")) request(0);
    ItemTip(kTipCreateEmpty);
    if (ImGui::MenuItem("Create Cube")) request(1);
    ItemTip(kTipCreateCube);
    if (ImGui::MenuItem("Create Sphere")) request(2);
    ItemTip(kTipCreateSphere);
    if (ImGui::MenuItem("Create Cylinder")) request(3);
    ItemTip(kTipCreateCylinder);
    if (ImGui::MenuItem("Create Plane")) request(4);
    ItemTip(kTipCreatePlane);
    if (ImGui::MenuItem("Create Sprite")) request(5);
    ItemTip(kTipCreateSprite);
    if (ImGui::MenuItem("Create Particle System")) request(6);
    ItemTip(kTipCreateParticleSystem);
    if (ImGui::MenuItem("Create Audio Source")) request(7);
    ItemTip(kTipCreateAudioSource);
    if (ImGui::MenuItem("Create Text")) request(8);
    ItemTip(kTipCreateText);
    if (ImGui::MenuItem("Create Camera")) request(9);
    ItemTip(kTipCreateCamera);
    if (ImGui::MenuItem("Create Light")) request(10);
    ItemTip(kTipCreateLight);
    if (ImGui::MenuItem("Create Point Light")) request(14);
    ItemTip(kTipCreatePointLight);
    if (ImGui::MenuItem("Create Spot Light")) request(15);
    ItemTip(kTipCreateSpotLight);
    if (ImGui::MenuItem("Create UI Image")) request(11);
    ItemTip(kTipCreateUiImage);
    if (ImGui::MenuItem("Create UI Text")) request(12);
    ItemTip(kTipCreateUiText);
    if (ImGui::MenuItem("Create UI Button")) request(13);
    ItemTip(kTipCreateUiButton);
}

void EditorScene::ExecutePendingHierarchyAction() {
    if (m_playing) {
        // Play中は構造変更を実行しない（保留分は破棄する）。
        m_pendingInstantiatePrefabPath.clear();
        m_pendingInstantiatePrefabParent = 0;
        m_pendingCreatePrefab = false;
        m_pendingDeleteIds.clear();
        m_pendingDuplicateIds.clear();
        m_pendingCreateKind = -1;
        m_pendingCreateParent = 0;
        m_pendingHierarchyMove = false;
        m_pendingHierarchyMoveIds.clear();
        return;
    }
    if (!m_pendingInstantiatePrefabPath.empty()) {
        InstantiatePrefabAsset(m_pendingInstantiatePrefabPath, m_pendingInstantiatePrefabParent);
        m_pendingInstantiatePrefabPath.clear();
        m_pendingInstantiatePrefabParent = 0;
    }
    if (m_pendingCreatePrefab) {
        m_pendingCreatePrefab = false;
        CreatePrefabsFromSelection();
    }
    if (!m_pendingDeleteIds.empty()) {
        for (std::uint32_t id : m_pendingDeleteIds) {
            m_scene.DestroyEntity(id);
        }
        m_pendingDeleteIds.clear();
        PruneSelection();
    }
    if (!m_pendingDuplicateIds.empty()) {
        std::vector<std::uint32_t> newIds;
        for (std::uint32_t id : m_pendingDuplicateIds) {
            const std::uint32_t newId = m_scene.DuplicateEntity(id);
            if (newId != 0) {
                newIds.push_back(newId);
            }
        }
        m_pendingDuplicateIds.clear();
        if (!newIds.empty()) {
            m_selectedIds = newIds;
            m_selectionAnchorId = newIds.back();
        }
    }
    if (m_pendingHierarchyMove) {
        m_pendingHierarchyMove = false;
        if (m_scene.ReparentEntities(m_pendingHierarchyMoveIds, m_pendingHierarchyMoveParent,
                                     m_pendingHierarchyMoveBefore)) {
            // 移動先の親を開いて、結果が見えるようにする（選択はIDで保たれる）。
            if (m_pendingHierarchyMoveParent != 0) {
                m_hierarchyOpenIds.insert(m_pendingHierarchyMoveParent);
            }
        }
        m_pendingHierarchyMoveIds.clear();
    }
    if (m_pendingCreateKind < 0) {
        return;
    }
    const int kind = m_pendingCreateKind;
    const std::uint32_t parentId = m_pendingCreateParent;
    m_pendingCreateKind = -1;
    m_pendingCreateParent = 0;

    Engine::Entity* entity = nullptr;
    switch (kind) {
    case 0: entity = &m_scene.CreateEntity("Entity"); break;
    case 1:
        entity = &m_scene.CreateEntity("Cube");
        entity->meshRenderer = Engine::MeshRendererComponent{};
        break;
    case 2:
        entity = &m_scene.CreateEntity("Sphere");
        entity->meshRenderer = Engine::MeshRendererComponent{
            Engine::MeshType::Sphere, {1.0f, 1.0f, 1.0f, 1.0f}, false, 1.0f};
        break;
    case 3:
        entity = &m_scene.CreateEntity("Cylinder");
        entity->meshRenderer = Engine::MeshRendererComponent{
            Engine::MeshType::Cylinder, {1.0f, 1.0f, 1.0f, 1.0f}, false, 1.0f};
        break;
    case 4:
        entity = &m_scene.CreateEntity("Plane");
        entity->meshRenderer = Engine::MeshRendererComponent{
            Engine::MeshType::Plane, {1.0f, 1.0f, 1.0f, 1.0f}, false, 1.0f};
        break;
    case 5:
        entity = &m_scene.CreateEntity("Sprite");
        entity->transform.position = {0.0f, 0.5f, 0.0f};
        entity->spriteRenderer = Engine::SpriteRendererComponent{};
        break;
    case 6:
        entity = &m_scene.CreateEntity("Particle System");
        entity->transform.position = {0.0f, 0.5f, 0.0f};
        entity->particleEmitter = Engine::ParticleEmitterComponent{};
        break;
    case 7:
        entity = &m_scene.CreateEntity("Audio Source");
        entity->audioSource = Engine::AudioSourceComponent{};
        break;
    case 8:
        entity = &m_scene.CreateEntity("Text");
        entity->transform.position = {0.0f, 0.5f, 0.0f};
        entity->textRenderer = Engine::TextRendererComponent{};
        break;
    case 9:
        entity = &m_scene.CreateEntity("Camera");
        entity->camera = Engine::CameraComponent{};
        break;
    case 10:
        entity = &m_scene.CreateEntity("Light");
        entity->light = Engine::LightComponent{};
        break;
    case 14:
        entity = &m_scene.CreateEntity("Point Light");
        entity->transform.position = {0.0f, 2.0f, 0.0f};
        entity->light = Engine::LightComponent{};
        entity->light->type = Engine::LightType::Point;
        entity->light->castShadow = false; // 局所ライトの影は既定で無効
        break;
    case 15:
        entity = &m_scene.CreateEntity("Spot Light");
        entity->transform.position = {0.0f, 3.0f, 0.0f};
        entity->transform.rotation = {1.5707963f, 0.0f, 0.0f}; // 下向き
        entity->light = Engine::LightComponent{};
        entity->light->type = Engine::LightType::Spot;
        entity->light->castShadow = false;
        break;
    case 11:
        entity = &m_scene.CreateEntity("UI Image");
        entity->uiElement = Engine::MakeDefaultUiImage();
        break;
    case 12:
        entity = &m_scene.CreateEntity("UI Text");
        entity->uiElement = Engine::MakeDefaultUiText();
        break;
    case 13:
        entity = &m_scene.CreateEntity("UI Button");
        entity->uiElement = Engine::MakeDefaultUiButton();
        break;
    default: return;
    }
    entity->parentId = parentId;
    SetSingleSelection(entity->id);
    m_selectionAnchorId = entity->id;
}

void EditorScene::DrawProjectPanel() {
    namespace fs = std::filesystem;
    ImGui::Begin("Project");

    const fs::path sceneDir(GetProjectDirectory());
    const fs::path assetsDir = sceneDir / L"assets";

    ImGui::BeginDisabled(m_playing);
    if (ImGui::Button("Import Asset...")) {
        const std::wstring path =
            ShowFileDialog(m_engine->GetWindow().GetHandle(), false, DialogKind::Asset, L"");
        if (!path.empty()) {
            ImportAssetFile(path);
        }
    }
    ItemTipWithReason(m_playing, kTipProjectImportAsset, kTipPlayFileReason);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled(m_projectPath.empty() ? "assets/ under the scene folder"
                                              : "project assets/");

    // 検索ボックス（部分一致、大文字小文字を区別しない）。
    const bool hasSearchText = m_assetSearchBuffer[0] != '\0';
    const float clearButtonWidth = 52.0f;
    ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x -
                                                (hasSearchText
                                                     ? clearButtonWidth +
                                                           ImGui::GetStyle().ItemSpacing.x
                                                     : 0.0f)));
    ImGui::InputTextWithHint("##AssetSearch", "Search assets...", m_assetSearchBuffer,
                             sizeof(m_assetSearchBuffer));
    ItemTip(kTipProjectSearch);
    if (hasSearchText) {
        ImGui::SameLine();
        if (ImGui::Button("Clear", ImVec2(clearButtonWidth, 0.0f))) {
            m_assetSearchBuffer[0] = '\0';
        }
        ItemTip(kTipProjectSearchClear);
    }
    const std::string searchText = m_assetSearchBuffer;

    // 表示モード（リスト / グリッド）とサムネイルサイズ。
    ImGui::TextDisabled("View:");
    ImGui::SameLine();
    int viewMode = m_assetViewMode == AssetViewMode::Grid ? 1 : 0;
    if (ImGui::RadioButton("List", &viewMode, 0)) {
        m_assetViewMode = AssetViewMode::List;
    }
    ItemTip(kTipProjectViewList);
    ImGui::SameLine();
    if (ImGui::RadioButton("Grid", &viewMode, 1)) {
        m_assetViewMode = AssetViewMode::Grid;
    }
    ItemTip(kTipProjectViewGrid);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    SliderFloatField("Thumbnail Size", &m_thumbnailSize, 48.0f, 128.0f, "%.0f");
    NumericItemTip(kTipProjectThumbnailSize);
    ImGui::Separator();

    // プロジェクトのシーン一覧（ダブルクリックで開く。開始シーンには印を付ける）。
    if (!m_projectPath.empty()) {
        ImGui::TextDisabled("Scenes");
        const fs::path scenesDir = sceneDir / L"scenes";
        struct SceneEntry {
            std::string name;
            std::string relative;
            std::wstring fullPath;
        };
        std::vector<SceneEntry> scenes;
        std::error_code error;
        for (const fs::directory_entry& entry : fs::directory_iterator(scenesDir, error)) {
            // .prefab.json はプレハブでありシーン一覧には出さない。
            if (!entry.is_regular_file() ||
                ClassifyAssetPath(WideToUtf8(entry.path().filename().generic_wstring())) !=
                    AssetKind::Scene) {
                continue;
            }
            SceneEntry sceneEntry;
            sceneEntry.name = WideToUtf8(entry.path().filename().generic_wstring());
            sceneEntry.relative =
                WideToUtf8(fs::relative(entry.path(), sceneDir).generic_wstring());
            sceneEntry.fullPath = entry.path().wstring();
            if (MatchesAssetFilter(sceneEntry.relative, searchText)) {
                scenes.push_back(std::move(sceneEntry));
            }
        }
        std::sort(scenes.begin(), scenes.end(),
                  [](const SceneEntry& a, const SceneEntry& b) {
                      return CompareAssetNames(a.name, b.name) < 0;
                  });
        if (scenes.empty()) {
            ImGui::TextDisabled(searchText.empty() ? "No scenes."
                                                   : "No scenes match the search.");
        }
        for (const SceneEntry& sceneEntry : scenes) {
            ImGui::PushID(sceneEntry.relative.c_str());
            ImGui::TextColored(AssetKindColor(AssetKind::Scene), "%s",
                               AssetKindLabel(AssetKind::Scene));
            ImGui::SameLine();
            const std::string label = sceneEntry.relative == m_projectSettings.startScene
                                          ? sceneEntry.name + "  (start)"
                                          : sceneEntry.name;
            // クリックで参照先表示の対象にし、ダブルクリックで開く。
            if (ImGui::Selectable(label.c_str(),
                                  sceneEntry.relative == m_selectedAssetPath)) {
                m_selectedAssetPath = sceneEntry.relative;
            }
            if (ImGui::IsItemHovered()) {
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                    ImGui::SetTooltip("%s", sceneEntry.relative.c_str());
                }
                if (!m_playing && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    RequestAction(PendingAction::OpenSceneFile, sceneEntry.fullPath);
                }
            }
            if (ImGui::BeginPopupContextItem("SceneContext")) {
                m_selectedAssetPath = sceneEntry.relative;
                if (ImGui::MenuItem("Open", nullptr, false, !m_playing)) {
                    RequestAction(PendingAction::OpenSceneFile, sceneEntry.fullPath);
                }
                ItemTipWithReason(m_playing, kTipSceneEntryOpen, kTipPlayFileReason);
                if (ImGui::MenuItem("Show References")) {
                    m_showAssetReferences = true;
                    m_assetRefFocusRequested = true;
                }
                ItemTip(kTipAssetShowReferences);
                ImGui::Separator();
                if (ImGui::MenuItem("Rename", nullptr, false, !m_playing)) {
                    RequestAssetRename(m_assetOpUi, sceneEntry.relative, false);
                }
                ItemTipWithReason(m_playing, kTipAssetRename, kTipPlayFileReason);
                if (ImGui::MenuItem("Delete", nullptr, false, !m_playing)) {
                    RequestAssetDelete(m_assetOpUi, MakeAssetOperationContext(),
                                       sceneEntry.relative, false);
                }
                ItemTipWithReason(m_playing, kTipAssetDelete, kTipPlayFileReason);
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        ImGui::Separator();
    }

    if (!fs::exists(assetsDir)) {
        ImGui::TextDisabled("No assets folder yet. Import a texture or OBJ model.");
        ImGui::BeginDisabled(m_playing);
        if (ImGui::Button("New Folder")) {
            RequestCreateFolder(m_assetOpUi, "assets");
        }
        ItemTipWithReason(m_playing, kTipProjectNewFolder, kTipPlayFileReason);
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }

    // アセットパスを収集し、変化があったときだけツリーを作り直す。
    // サムネイル対象は更新情報（更新時刻＋サイズ）も集める。
    std::vector<std::string> assetPaths;
    std::map<std::string, ThumbnailFileStamp> stamps;
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(assetsDir, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        std::error_code entryError;
        if (it->is_directory(entryError)) {
            // 空フォルダも表示できるよう、フォルダ自体も収集する（末尾 '/' 付き）。
            assetPaths.push_back(
                WideToUtf8(fs::relative(it->path(), sceneDir).generic_wstring()) + "/");
            continue;
        }
        if (!it->is_regular_file()) {
            continue;
        }
        const std::string relative =
            WideToUtf8(fs::relative(it->path(), sceneDir).generic_wstring());
        const AssetKind kind = ClassifyAssetPath(relative);
        if (kind == AssetKind::Other || kind == AssetKind::Scene) {
            continue;
        }
        assetPaths.push_back(relative);
        if (AssetHasThumbnail(kind)) {
            stamps[relative] = MakeThumbnailFileStamp(*it);
        }
    }
    if (assetPaths != m_cachedAssetPaths) {
        m_cachedAssetPaths = assetPaths;
        m_assetTree = BuildAssetTree(assetPaths);
    }

    // 消えた・変わったアセットのサムネイルを整理し、生成待ちを少しずつ処理する。
    m_assetStamps = stamps;
    m_thumbnailQueue.Prune(m_assetStamps);
    for (auto it = m_thumbnails.begin(); it != m_thumbnails.end();) {
        const auto stampIt = m_assetStamps.find(it->first);
        if (stampIt == m_assetStamps.end() ||
            !m_thumbnailQueue.IsReady(it->first, stampIt->second)) {
            it = m_thumbnails.erase(it);
        } else {
            ++it;
        }
    }
    ProcessThumbnailQueue();

    const AssetTreeNode filteredTree = FilterAssetTree(m_assetTree, searchText);
    const int totalCount = static_cast<int>(CountAssetFiles(m_assetTree));
    const int shownCount = static_cast<int>(CountAssetFiles(filteredTree));
    if (searchText.empty()) {
        ImGui::TextDisabled("Assets (%d)", totalCount);
    } else {
        ImGui::TextDisabled("Assets (%d / %d)", shownCount, totalCount);
    }
    if (!searchText.empty() && shownCount == 0 && filteredTree.children.empty()) {
        ImGui::TextDisabled("No assets match the search.");
    } else if (m_assetViewMode == AssetViewMode::Grid) {
        DrawAssetGridBrowser(!searchText.empty());
    } else if (totalCount == 0 && m_assetTree.children.empty()) {
        ImGui::TextDisabled("No assets yet. Import a texture or OBJ model.");
    } else {
        for (const AssetTreeNode& child : filteredTree.children) {
            DrawAssetTreeNode(child, !searchText.empty());
        }
    }

    // パネル背景: ドロップ先と新規フォルダ作成の受け皿。
    // グリッド表示では現在フォルダ、リスト表示では assets ルートが対象になる。
    if (m_assetViewMode == AssetViewMode::Grid) {
        // 検索で一致が無い等、ブラウザを描かなかった場合でも現在フォルダを
        // 実在するフォルダへ寄せておく。
        m_assetGridFolder = ResolveAssetGridFolder(m_assetTree, m_assetGridFolder);
    }
    {
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        ImGui::InvisibleButton("##AssetPanelBackground",
                               {avail.x, std::max(avail.y - 2.0f, 24.0f)});
        if (m_assetViewMode == AssetViewMode::Grid) {
            HandleAssetGridBackgroundInteraction(m_assetGridFolder);
        } else {
            HandleAssetsRootInteraction("AssetPanelBackground");
        }
    }

    // 描画中に集めた適用要求を、描画後に実行する。
    if (!m_pendingAssetPath.empty()) {
        ApplyAssetDrop(m_pendingAssetPath, m_pendingAssetCreate);
        m_pendingAssetPath.clear();
        m_pendingAssetCreate = false;
    }
    ImGui::End();
}

void EditorScene::DrawAssetTreeNode(const AssetTreeNode& node, bool forceOpen) {
    if (node.isFolder) {
        if (forceOpen) {
            ImGui::SetNextItemOpen(true);
        }
        const ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                                         ImGuiTreeNodeFlags_SpanAvailWidth |
                                         ImGuiTreeNodeFlags_DefaultOpen;
        const bool open =
            ImGui::TreeNodeEx(node.path.c_str(), flags, "%s (%d)", node.name.c_str(),
                              static_cast<int>(CountAssetFiles(node)));
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::SetTooltip("%s", node.path.c_str());
        }
        HandleAssetFolderInteraction(node);
        if (open) {
            for (const AssetTreeNode& child : node.children) {
                DrawAssetTreeNode(child, forceOpen);
            }
            ImGui::TreePop();
        }
        return;
    }

    ImGui::PushID(node.path.c_str());
    constexpr float kRowThumbnailSize = 28.0f;
    DrawAssetRowThumbnail(node, kRowThumbnailSize);
    ImGui::SameLine();
    // サムネイルの高さに合わせて文字を中央へ寄せる。
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() +
                         (kRowThumbnailSize - ImGui::GetTextLineHeight()) * 0.5f);
    ImGui::TextColored(AssetKindColor(node.kind), "%s", AssetKindLabel(node.kind));
    ImGui::SameLine();
    if (ImGui::Selectable(node.name.c_str(), node.path == m_selectedAssetPath)) {
        m_selectedAssetPath = node.path;
    }
    HandleAssetItemInteraction(node);
    ImGui::PopID();
}

void EditorScene::HandleAssetItemInteraction(const AssetTreeNode& node) {
    if (ImGui::IsItemHovered()) {
        // 説明表示と参照件数の走査は、表示遅延を過ぎてから行う
        // （タイルをなぞるだけの移動で毎フレーム走査しないため）。
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            const auto stampIt = m_assetStamps.find(node.path);
            const bool pending = stampIt != m_assetStamps.end() &&
                                 m_thumbnailQueue.IsPending(node.path, stampIt->second);
            // 走査済みであれば参照件数も添える（現在のシーン分を含む）。
            std::string usageText;
            if (m_assetRefCacheValid) {
                const std::size_t usageCount =
                    CountAssetReferences(m_assetRefIndex, node.path) +
                    CurrentSceneReferenceHits(m_scene, ReferenceCurrentScenePath(), node.path)
                        .size();
                usageText = usageCount == 0
                                ? "\nどこでも使われていません"
                                : "\n" + std::to_string(usageCount) + " か所で使われています";
            }
            if (pending) {
                ImGui::SetTooltip("%s\n%s%s\nサムネイル生成中...\n%s", node.path.c_str(),
                                  AssetKindName(node.kind), usageText.c_str(),
                                  kTipAssetTileHint);
            } else {
                ImGui::SetTooltip("%s\n%s%s\n%s", node.path.c_str(),
                                  AssetKindName(node.kind), usageText.c_str(),
                                  kTipAssetTileHint);
            }
        }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            m_pendingAssetPath = node.path;
            m_pendingAssetCreate = false;
        }
    }
    if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("MUDX_ASSET", node.path.c_str(), node.path.size() + 1);
        std::uint32_t thumbWidth = 0;
        std::uint32_t thumbHeight = 0;
        bool thumbHasAlpha = false;
        if (ID3D11ShaderResourceView* view =
                GetOrRequestThumbnailView(node, thumbWidth, thumbHeight, thumbHasAlpha)) {
            const Core::ThumbnailFitRect fit = Core::FitThumbnailRect(
                static_cast<float>(thumbWidth), static_cast<float>(thumbHeight), 48.0f, 48.0f);
            ImGui::Image(reinterpret_cast<ImTextureID>(view), {fit.width, fit.height});
        }
        ImGui::TextUnformatted(node.path.c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginPopupContextItem("AssetContext")) {
        m_selectedAssetPath = node.path;
        if (m_playing) {
            ImGui::TextDisabled("Only Apply (value change) is available during Play.");
        }
        if (node.kind == AssetKind::Prefab) {
            if (ImGui::MenuItem("Instantiate", nullptr, false, !m_playing)) {
                m_pendingAssetPath = node.path;
                m_pendingAssetCreate = true;
            }
            StructuralItemTip(m_playing, kTipAssetInstantiate);
        } else {
            if (ImGui::MenuItem("Apply")) {
                m_pendingAssetPath = node.path;
                m_pendingAssetCreate = false;
            }
            ItemTip(kTipAssetApply);
            if (ImGui::MenuItem("Create Entity", nullptr, false, !m_playing)) {
                m_pendingAssetPath = node.path;
                m_pendingAssetCreate = true;
            }
            StructuralItemTip(m_playing, kTipAssetCreateEntity);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Show References")) {
            m_showAssetReferences = true;
            m_assetRefFocusRequested = true;
        }
        ItemTip(kTipAssetShowReferences);
        ImGui::Separator();
        DrawAssetOperationMenuItems(node.path, false);
        ImGui::EndPopup();
    }
}

void EditorScene::CreateMaterialAsset(const std::string& folderPath) {
    namespace fs = std::filesystem;
    if (m_playing) {
        return;
    }
    std::string normalizedFolder;
    const bool underAssets =
        NormalizeProjectRelativePath(folderPath, normalizedFolder) &&
        (IsSamePrefabPath(normalizedFolder, "assets") ||
         IsUnderAssetsDirectory(normalizedFolder));
    if (!underAssets) {
        ShowResult("New Material Failed",
                   "Materials can only be created under the assets folder.");
        return;
    }
    const fs::path projectDir(GetProjectDirectory());
    const fs::path folderFull = projectDir /
        fs::path(std::u8string(normalizedFolder.begin(), normalizedFolder.end()));
    std::error_code error;
    if (!fs::is_directory(folderFull, error) || error) {
        ShowResult("New Material Failed", "The destination folder does not exist.");
        return;
    }
    // 一意な名前で作成する（Material.material.json、Material_1...）。
    std::string relativePath;
    for (int suffix = 0;; ++suffix) {
        const std::string name = suffix == 0
                                     ? "Material.material.json"
                                     : "Material_" + std::to_string(suffix) + ".material.json";
        relativePath = normalizedFolder + "/" + name;
        const fs::path candidate = projectDir /
            fs::path(std::u8string(relativePath.begin(), relativePath.end()));
        if (!fs::exists(candidate, error)) {
            break;
        }
    }
    const fs::path fullPath = projectDir /
        fs::path(std::u8string(relativePath.begin(), relativePath.end()));
    if (!WriteTextFile(fullPath.wstring(),
                       Engine::SerializeMaterialJson(Engine::MaterialData{}))) {
        ShowResult("New Material Failed", "Could not write the material file.");
        return;
    }
    m_selectedAssetPath = relativePath;
    m_cachedAssetPaths.clear(); // Projectパネルの再構築
    Core::LogInfo("Editor: material created: " + relativePath);
}

void EditorScene::DrawAssetOperationMenuItems(const std::string& path, bool isFolder) {
    if (ImGui::MenuItem("Rename", nullptr, false, !m_playing)) {
        RequestAssetRename(m_assetOpUi, path, isFolder);
    }
    ItemTipWithReason(m_playing, kTipAssetRename, kTipPlayFileReason);
    if (ImGui::MenuItem("Delete", nullptr, false, !m_playing)) {
        RequestAssetDelete(m_assetOpUi, MakeAssetOperationContext(), path, isFolder);
    }
    ItemTipWithReason(m_playing, kTipAssetDelete, kTipPlayFileReason);
    if (ImGui::MenuItem("New Folder", nullptr, false, !m_playing)) {
        RequestCreateFolder(m_assetOpUi, isFolder ? path : AssetParentPath(path));
    }
    ItemTipWithReason(m_playing, kTipAssetNewFolder, kTipPlayFileReason);
    if (ImGui::MenuItem("New Material", nullptr, false, !m_playing)) {
        CreateMaterialAsset(isFolder ? path : AssetParentPath(path));
    }
    ItemTipWithReason(m_playing, kTipAssetNewMaterial, kTipPlayFileReason);
}

void EditorScene::HandleAssetFolderInteraction(const AssetTreeNode& node) {
    const bool isAssetsRoot = IsSamePrefabPath(node.path, "assets");
    // フォルダ自体のドラッグ（assets ルートは動かせない）。
    if (!m_playing && !isAssetsRoot && ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("MUDX_ASSET_FOLDER", node.path.c_str(),
                                  node.path.size() + 1);
        ImGui::TextUnformatted(node.path.c_str());
        ImGui::EndDragDropSource();
    }
    // ファイル/フォルダのドロップ受け付け（このフォルダへ移動する）。
    if (!m_playing && ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
            RequestAssetMove(m_assetOpUi, static_cast<const char*>(payload->Data), false,
                             node.path);
        }
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET_FOLDER")) {
            RequestAssetMove(m_assetOpUi, static_cast<const char*>(payload->Data), true,
                             node.path);
        }
        ImGui::EndDragDropTarget();
    }
    // グリッド見出しではIDスタックが共通のため、フォルダごとにIDを分ける
    // （同じポップアップIDだと複数フォルダ分のメニューが重なって出る）。
    ImGui::PushID(node.path.c_str());
    if (ImGui::BeginPopupContextItem("FolderContext")) {
        if (isAssetsRoot) {
            if (ImGui::MenuItem("New Folder", nullptr, false, !m_playing)) {
                RequestCreateFolder(m_assetOpUi, "assets");
            }
            ItemTipWithReason(m_playing, kTipAssetNewFolder, kTipPlayFileReason);
            if (ImGui::MenuItem("New Material", nullptr, false, !m_playing)) {
                CreateMaterialAsset("assets");
            }
            ItemTipWithReason(m_playing, kTipAssetNewMaterial, kTipPlayFileReason);
        } else {
            DrawAssetOperationMenuItems(node.path, true);
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

void EditorScene::HandleAssetsRootInteraction(const char* idScope) {
    if (!m_playing && ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
            RequestAssetMove(m_assetOpUi, static_cast<const char*>(payload->Data), false,
                             "assets");
        }
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET_FOLDER")) {
            RequestAssetMove(m_assetOpUi, static_cast<const char*>(payload->Data), true,
                             "assets");
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::PushID(idScope);
    if (ImGui::BeginPopupContextItem("AssetsRootContext")) {
        if (ImGui::MenuItem("New Folder", nullptr, false, !m_playing)) {
            RequestCreateFolder(m_assetOpUi, "assets");
        }
        ItemTipWithReason(m_playing, kTipAssetNewFolder, kTipPlayFileReason);
        if (ImGui::MenuItem("New Material", nullptr, false, !m_playing)) {
            CreateMaterialAsset("assets");
        }
        ItemTipWithReason(m_playing, kTipAssetNewMaterial, kTipPlayFileReason);
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

AssetOperationContext EditorScene::MakeAssetOperationContext() const {
    AssetOperationContext ctx;
    ctx.baseDir = std::filesystem::path(GetProjectDirectory());
    ctx.projectOpen = !m_projectPath.empty();
    if (!m_scenePath.empty()) {
        std::string relativeUtf8;
        if (TryMakeProjectRelativePath(std::filesystem::path(m_scenePath), ctx.baseDir,
                                       relativeUtf8)) {
            ctx.currentSceneRelative = relativeUtf8;
        }
    }
    ctx.currentScene = &m_scene;
    return ctx;
}

void EditorScene::DrawAssetOperationPopups() {
    DrawAssetOperationDialogs(m_assetOpUi, !m_playing);
    if (m_assetOpUi.executeRequested) {
        ExecutePendingAssetOperation();
    }
}

void EditorScene::ExecutePendingAssetOperation() {
    const AssetOperationKind kind = m_assetOpUi.executeKind;
    const std::string target = m_assetOpUi.executeTarget;
    const bool isFolder = m_assetOpUi.executeIsFolder;
    const std::string argument = m_assetOpUi.executeArgument;
    m_assetOpUi.executeRequested = false;
    if (m_playing) {
        ShowResult("Asset Operation", "Asset operations are not available during Play.");
        return;
    }
    const AssetOperationContext ctx = MakeAssetOperationContext();
    AssetOperationResult result;
    switch (kind) {
    case AssetOperationKind::Rename:
        result = ExecuteAssetRename(ctx, target, isFolder, argument);
        break;
    case AssetOperationKind::Move:
        result = ExecuteAssetMove(ctx, target, isFolder, argument);
        break;
    case AssetOperationKind::Delete:
        result = ExecuteAssetDelete(ctx, target, isFolder);
        break;
    case AssetOperationKind::CreateFolder: {
        std::string created;
        result = ExecuteCreateFolder(ctx, argument, created);
        if (result.success) {
            // 作成直後に名前を付けられるよう改名ダイアログを開く。
            RequestAssetRename(m_assetOpUi, created, true);
        }
        break;
    }
    }
    ApplyAssetOperationResult(result);
    std::string message = result.message;
    for (const std::string& warning : result.warnings) {
        message += "\n\nWarning: " + warning;
    }
    if (result.success) {
        Core::LogInfo("Editor: asset operation completed: " + result.mapping.oldPath);
        if (kind != AssetOperationKind::CreateFolder) {
            ShowResult("Asset Operation", message);
        }
    } else {
        Core::LogError("Editor: asset operation failed: " + result.message);
        ShowResult("Asset Operation Failed", message);
    }
}

void EditorScene::ApplyAssetOperationResult(const AssetOperationResult& result) {
    namespace fs = std::filesystem;
    if (!result.success && !result.partialFailure) {
        return; // ロールバック済みで何も変わっていない
    }
    const AssetPathMapping& mapping = result.mapping;
    const fs::path baseDir(GetProjectDirectory());
    const auto fullPathOf = [&baseDir](const std::string& relativePath) {
        return baseDir / fs::path(std::u8string(relativePath.begin(), relativePath.end()));
    };

    if (!mapping.isDelete && result.targetAtNewLocation) {
        // メモリ上の現在のシーンの参照を追随させる（未保存変更にも効く）。
        // 参照書き換えで変わった分は未保存状態になる（勝手に保存しない）。
        RemapSceneAssetPaths(m_scene, mapping);
        if (result.startSceneChanged) {
            RemapAssetPath(mapping, m_projectSettings.startScene);
        }
        // Undo履歴のスナップショットも追随させ、ファイル操作自体は
        // Undo対象にしない（戻っても新しいパスを指し続ける）。
        m_undoHistory.TransformSnapshots([&mapping](std::string& json) {
            std::string rewritten;
            int count = 0;
            if (RewriteSceneJsonText(json, mapping, rewritten, count) && count > 0) {
                Engine::Scene snapshotScene;
                json = snapshotScene.Deserialize(rewritten) ? snapshotScene.Serialize()
                                                             : rewritten;
            }
        });
        // マテリアルの編集セッションと補助状態も追随させる
        // （キーとテクスチャパスの付け替え）。
        m_materialEdit.RemapPaths([&mapping](std::string& path) {
            return RemapAssetPath(mapping, path);
        });
        m_undoHistory.TransformAuxiliary([&mapping](std::string& auxiliary) {
            auxiliary = MaterialEditSession::RemapAuxiliaryPaths(
                auxiliary, [&mapping](std::string& path) {
                    return RemapAssetPath(mapping, path);
                });
        });
        if (result.currentSceneFileRewritten) {
            // 保存済み基準は書き換え後のディスク内容に合わせる。
            Engine::Scene diskScene;
            if (diskScene.Deserialize(result.currentSceneDiskText)) {
                m_savedJson = diskScene.Serialize();
            }
        }
        if (result.currentSceneMoved) {
            const std::string oldBookmarkKey = m_bookmarkSceneKey;
            // フォルダ移動の場合は配下のシーンパスを付け替える。
            std::string remappedSceneRelative;
            if (TryMakeProjectRelativePath(fs::path(m_scenePath), baseDir,
                                           remappedSceneRelative) &&
                RemapAssetPath(mapping, remappedSceneRelative)) {
                m_scenePath = fullPathOf(remappedSceneRelative).wstring();
            }
            const std::string newBookmarkKey = CurrentBookmarkSceneKey();
            if (oldBookmarkKey != newBookmarkKey) {
                const auto bookmarkIt = m_cameraBookmarks.find(oldBookmarkKey);
                if (bookmarkIt != m_cameraBookmarks.end()) {
                    m_cameraBookmarks[newBookmarkKey] = bookmarkIt->second;
                    m_cameraBookmarks.erase(bookmarkIt);
                }
            }
            RefreshCameraBookmarkScene();
            SaveCameraBookmarks();
        }
        // 最近使ったシーンのパスを追随させる。
        bool recentChanged = false;
        for (RecentItem& item : m_recentItems.scenes) {
            std::string relativeUtf8;
            if (!TryMakeProjectRelativePath(fs::path(Utf8ToWide(item.path)), baseDir,
                                            relativeUtf8)) {
                continue;
            }
            std::string remapped = relativeUtf8;
            if (RemapAssetPath(mapping, remapped)) {
                item.path = WideToUtf8(fullPathOf(remapped).generic_wstring());
                recentChanged = true;
            }
        }
        if (recentChanged) {
            SaveEditorSettings();
        }
        // 復旧候補のパスと内容を追随させる。
        for (RecoveryCandidate& candidate : m_recoveryCandidates) {
            std::string rewrittenJson;
            int rewrittenCount = 0;
            if (RewriteSceneJsonText(candidate.sceneJson, mapping, rewrittenJson,
                                     rewrittenCount) &&
                rewrittenCount > 0) {
                candidate.sceneJson = rewrittenJson;
            }
            std::string remappedScenePath = candidate.meta.scenePath;
            if (RemapAssetPath(mapping, remappedScenePath)) {
                candidate.meta.scenePath = remappedScenePath;
                // 自動保存ファイルの書き換えに失敗した場合は旧パスを保持する。
                const fs::path newAutosaveFile =
                    AutosaveFilePathFor(baseDir, remappedScenePath);
                std::error_code existsError;
                if (fs::exists(newAutosaveFile, existsError) && !existsError) {
                    candidate.autosaveFile = newAutosaveFile;
                }
            }
        }
        // 次回の自動保存でメモリ上の内容を書き直させる。
        m_lastAutosavedJson.clear();
        if (AssetPathMatchesMapping(mapping, m_selectedAssetPath)) {
            std::string remapped = m_selectedAssetPath;
            RemapAssetPath(mapping, remapped);
            m_selectedAssetPath = remapped;
        }
        // グリッド表示の現在フォルダも追随させる（改名・移動先へ入り直す）。
        if (AssetPathMatchesMapping(mapping, m_assetGridFolder)) {
            std::string remapped = m_assetGridFolder;
            RemapAssetPath(mapping, remapped);
            m_assetGridFolder = remapped;
        }
    }

    if (mapping.isDelete) {
        if (AssetPathMatchesMapping(mapping, m_selectedAssetPath)) {
            m_selectedAssetPath.clear();
        }
        // 削除されたマテリアルは編集セッションと補助状態から外す
        // （Undoで削除済みファイルが復活しないようにする）。
        for (const std::string& deletedPath : result.affectedOldPaths) {
            if (ClassifyAssetPath(deletedPath) != AssetKind::Material) {
                continue;
            }
            if (m_materialEdit.HasPreview() &&
                m_materialEdit.PreviewPath() == deletedPath) {
                m_sceneRenderer.ClearMaterialPreview(deletedPath);
            }
            m_materialEdit.ForgetPath(deletedPath);
            m_undoHistory.TransformAuxiliary([&deletedPath](std::string& auxiliary) {
                auxiliary = MaterialEditSession::ErasePath(auxiliary, deletedPath);
            });
        }
        // 削除されたシーンの復旧候補・最近使った一覧・ブックマークを片付ける。
        m_recoveryCandidates.erase(
            std::remove_if(m_recoveryCandidates.begin(), m_recoveryCandidates.end(),
                           [&mapping](const RecoveryCandidate& candidate) {
                               return AssetPathMatchesMapping(mapping,
                                                              candidate.meta.scenePath);
                           }),
            m_recoveryCandidates.end());
        const std::size_t recentBefore = m_recentItems.scenes.size();
        m_recentItems.scenes.erase(
            std::remove_if(m_recentItems.scenes.begin(), m_recentItems.scenes.end(),
                           [&mapping, &baseDir](const RecentItem& item) {
                               std::string relativeUtf8;
                               return TryMakeProjectRelativePath(
                                          std::filesystem::path(Utf8ToWide(item.path)), baseDir,
                                          relativeUtf8) &&
                                      AssetPathMatchesMapping(mapping, relativeUtf8);
                           }),
            m_recentItems.scenes.end());
        if (m_recentItems.scenes.size() != recentBefore) {
            SaveEditorSettings();
        }
        bool bookmarksChanged = false;
        for (auto it = m_cameraBookmarks.begin(); it != m_cameraBookmarks.end();) {
            if (AssetPathMatchesMapping(mapping, it->first)) {
                it = m_cameraBookmarks.erase(it);
                bookmarksChanged = true;
            } else {
                ++it;
            }
        }
        if (bookmarksChanged) {
            SaveCameraBookmarks();
        }
    }

    // キャッシュ整合: 参照走査・ツリー・サムネイル・描画/アニメーション/音声。
    m_assetRefCacheValid = false;
    m_cachedAssetPaths.clear();
    m_sceneStatsValid = false; // テクスチャ情報が変わるため統計も作り直す
    const auto forgetPath = [this](const std::string& path) {
        m_thumbnails.erase(path);
        m_thumbnailQueue.Invalidate(path);
        m_thumbnailDecoder.Forget("thumb:" + path);
        m_sceneRenderer.ForgetAsset(path);
        m_animationSystem.ForgetMotion(path);
        m_engine->GetAudio().ForgetFailedPath(path);
    };
    for (const std::string& path : result.affectedOldPaths) {
        forgetPath(path);
    }
    for (const std::string& path : result.affectedNewPaths) {
        forgetPath(path);
    }
}

void EditorScene::DrawAssetRowThumbnail(const AssetTreeNode& node, float size) {
    const ImVec2 boxMin = ImGui::GetCursorScreenPos();
    std::uint32_t thumbWidth = 0;
    std::uint32_t thumbHeight = 0;
    bool thumbHasAlpha = false;
    ID3D11ShaderResourceView* view =
        GetOrRequestThumbnailView(node, thumbWidth, thumbHeight, thumbHasAlpha);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    if (view != nullptr) {
        DrawThumbnailImage(drawList, view, thumbWidth, thumbHeight, boxMin, size, thumbHasAlpha);
    } else {
        const auto stampIt = m_assetStamps.find(node.path);
        const bool pending = stampIt != m_assetStamps.end() &&
                             m_thumbnailQueue.IsPending(node.path, stampIt->second);
        DrawKindBadge(drawList, node.kind, boxMin, size, pending);
    }
    ImGui::Dummy({size, size});
}

void EditorScene::DrawAssetGridBrowser(bool searching) {
    // 現在フォルダを実在するフォルダへ解決する（削除・改名・外部変更への追随）。
    m_assetGridFolder = ResolveAssetGridFolder(m_assetTree, m_assetGridFolder);
    DrawAssetBreadcrumb();

    const float imageBoxSize = m_thumbnailSize;
    const float tileWidth = imageBoxSize + 12.0f;
    const float tileHeight = imageBoxSize + ImGui::GetTextLineHeight() * 2.0f + 14.0f;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const int columns =
        Core::ComputeThumbnailGridColumns(ImGui::GetContentRegionAvail().x, tileWidth, spacing);

    // 検索中は現在フォルダに限らず全体の一致一覧、通常は現在フォルダの中身。
    AssetFolderEntries entries;
    if (searching) {
        entries = CollectAssetSearchEntries(m_assetTree, std::string(m_assetSearchBuffer));
        ImGui::TextDisabled("Search results (%d)",
                            static_cast<int>(entries.folders.size() + entries.files.size()));
    } else {
        entries = CollectAssetFolderEntries(m_assetTree, m_assetGridFolder);
    }
    if (entries.folders.empty() && entries.files.empty()) {
        ImGui::TextDisabled(searching ? "No assets match the search."
                                      : "This folder is empty.");
        return;
    }

    // フォルダを先に、次にファイルを並べる。
    int column = 0;
    const auto placeTile = [&column, columns, spacing](auto&& drawTile) {
        if (column > 0) {
            ImGui::SameLine(0.0f, spacing);
        }
        drawTile();
        ++column;
        if (column >= columns) {
            column = 0;
        }
    };
    for (const AssetTreeNode* folder : entries.folders) {
        placeTile([this, folder, tileWidth, tileHeight, imageBoxSize]() {
            DrawAssetFolderTile(*folder, tileWidth, tileHeight, imageBoxSize);
        });
    }
    for (const AssetTreeNode* file : entries.files) {
        placeTile([this, file, tileWidth, tileHeight, imageBoxSize, searching]() {
            DrawAssetTile(*file, tileWidth, tileHeight, imageBoxSize, searching);
        });
    }
}

void EditorScene::DrawAssetBreadcrumb() {
    const std::vector<AssetBreadcrumbSegment> segments =
        AssetBreadcrumbSegments(m_assetGridFolder);
    for (std::size_t i = 0; i < segments.size(); ++i) {
        if (i > 0) {
            ImGui::SameLine();
            ImGui::TextDisabled(">");
            ImGui::SameLine();
        }
        ImGui::PushID(segments[i].path.c_str());
        const bool isCurrent = i + 1 == segments.size();
        if (isCurrent) {
            // 現在のフォルダは押された状態の色で示す（無効化すると
            // ドロップ先として使えなくなるため色だけ変える）。
            ImGui::PushStyleColor(ImGuiCol_Button,
                                  ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::SmallButton(segments[i].name.c_str())) {
            m_assetGridFolder = segments[i].path;
        }
        if (isCurrent) {
            ImGui::PopStyleColor();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            if (isCurrent) {
                ImGui::SetTooltip("%s\n現在のフォルダです。\n"
                                  "アセットをドロップすると移動できます（Play中は不可）。",
                                  segments[i].path.c_str());
            } else {
                ImGui::SetTooltip("%s\n%s", segments[i].path.c_str(), kTipBreadcrumbFolder);
            }
        }
        // 区間へのドロップで、そのフォルダへ移動できる（上位への移動手段）。
        if (!m_playing && ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                RequestAssetMove(m_assetOpUi, static_cast<const char*>(payload->Data), false,
                                 segments[i].path);
            }
            if (const ImGuiPayload* payload =
                    ImGui::AcceptDragDropPayload("MUDX_ASSET_FOLDER")) {
                RequestAssetMove(m_assetOpUi, static_cast<const char*>(payload->Data), true,
                                 segments[i].path);
            }
            ImGui::EndDragDropTarget();
        }
        if (ImGui::BeginPopupContextItem("BreadcrumbContext")) {
            if (IsSamePrefabPath(segments[i].path, "assets")) {
                if (ImGui::MenuItem("New Folder", nullptr, false, !m_playing)) {
                    RequestCreateFolder(m_assetOpUi, "assets");
                }
                ItemTipWithReason(m_playing, kTipAssetNewFolder, kTipPlayFileReason);
                if (ImGui::MenuItem("New Material", nullptr, false, !m_playing)) {
                    CreateMaterialAsset("assets");
                }
                ItemTipWithReason(m_playing, kTipAssetNewMaterial, kTipPlayFileReason);
            } else {
                DrawAssetOperationMenuItems(segments[i].path, true);
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::Separator();
}

void EditorScene::DrawAssetFolderTile(const AssetTreeNode& node, float tileWidth,
                                      float tileHeight, float imageBoxSize) {
    ImGui::PushID(node.path.c_str());
    const bool selected = node.path == m_selectedAssetPath;
    if (ImGui::InvisibleButton("##AssetFolderTile", {tileWidth, tileHeight})) {
        m_selectedAssetPath = node.path;
    }
    const ImVec2 tileMin = ImGui::GetItemRectMin();
    const ImVec2 tileMax = ImGui::GetItemRectMax();
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::SetTooltip("%s\nフォルダ（ダブルクリックで中へ入ります）",
                              node.path.c_str());
        }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            // フォルダへ入る。検索中に入った場合はフォルダ表示へ戻す。
            m_assetGridFolder = node.path;
            m_assetSearchBuffer[0] = '\0';
        }
    }

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImU32 background = selected ? IM_COL32(38, 74, 120, 255)
                                      : (hovered ? IM_COL32(48, 52, 62, 255)
                                                 : IM_COL32(32, 35, 42, 255));
    drawList->AddRectFilled(tileMin, tileMax, background, 4.0f);
    drawList->AddRect(tileMin, tileMax, IM_COL32(80, 86, 100, 255), 4.0f);

    const ImVec2 imageMin{tileMin.x + (tileWidth - imageBoxSize) * 0.5f, tileMin.y + 6.0f};
    DrawFolderIcon(drawList, imageMin, imageBoxSize);

    const float textY = imageMin.y + imageBoxSize + 4.0f;
    const std::string displayName = TruncateTextToWidth(node.name, tileWidth - 8.0f);
    const ImVec2 nameSize = ImGui::CalcTextSize(displayName.c_str());
    drawList->AddText({tileMin.x + (tileWidth - nameSize.x) * 0.5f, textY},
                      IM_COL32(230, 233, 240, 255), displayName.c_str());
    const std::string countText =
        std::to_string(CountAssetFiles(node)) + " file(s)";
    const ImVec2 countSize = ImGui::CalcTextSize(countText.c_str());
    drawList->AddText({tileMin.x + (tileWidth - countSize.x) * 0.5f,
                       textY + ImGui::GetTextLineHeight()},
                      IM_COL32(160, 165, 180, 255), countText.c_str());

    HandleAssetFolderInteraction(node);
    ImGui::PopID();
}

void EditorScene::HandleAssetGridBackgroundInteraction(const std::string& folderPath) {
    // 現在フォルダへのドロップ受け付け（このフォルダへ移動する）。
    if (!m_playing && ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
            RequestAssetMove(m_assetOpUi, static_cast<const char*>(payload->Data), false,
                             folderPath);
        }
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET_FOLDER")) {
            RequestAssetMove(m_assetOpUi, static_cast<const char*>(payload->Data), true,
                             folderPath);
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::PushID("AssetGridBackground");
    if (ImGui::BeginPopupContextItem("AssetGridBackgroundContext")) {
        if (ImGui::MenuItem("New Folder", nullptr, false, !m_playing)) {
            RequestCreateFolder(m_assetOpUi, folderPath);
        }
        ItemTipWithReason(m_playing, kTipAssetNewFolder, kTipPlayFileReason);
        if (ImGui::MenuItem("New Material", nullptr, false, !m_playing)) {
            CreateMaterialAsset(folderPath);
        }
        ItemTipWithReason(m_playing, kTipAssetNewMaterial, kTipPlayFileReason);
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

void EditorScene::DrawAssetTile(const AssetTreeNode& node, float tileWidth, float tileHeight,
                                float imageBoxSize, bool showPath) {
    ImGui::PushID(node.path.c_str());
    const bool selected = node.path == m_selectedAssetPath;
    if (ImGui::InvisibleButton("##AssetTile", {tileWidth, tileHeight})) {
        m_selectedAssetPath = node.path;
    }
    const ImVec2 tileMin = ImGui::GetItemRectMin();
    const ImVec2 tileMax = ImGui::GetItemRectMax();
    const bool hovered = ImGui::IsItemHovered();

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImU32 background = selected ? IM_COL32(38, 74, 120, 255)
                                      : (hovered ? IM_COL32(48, 52, 62, 255)
                                                 : IM_COL32(32, 35, 42, 255));
    drawList->AddRectFilled(tileMin, tileMax, background, 4.0f);
    drawList->AddRect(tileMin, tileMax, IM_COL32(80, 86, 100, 255), 4.0f);

    const ImVec2 imageMin{tileMin.x + (tileWidth - imageBoxSize) * 0.5f, tileMin.y + 6.0f};
    std::uint32_t thumbWidth = 0;
    std::uint32_t thumbHeight = 0;
    bool thumbHasAlpha = false;
    ID3D11ShaderResourceView* view =
        GetOrRequestThumbnailView(node, thumbWidth, thumbHeight, thumbHasAlpha);
    if (view != nullptr) {
        DrawThumbnailImage(drawList, view, thumbWidth, thumbHeight, imageMin, imageBoxSize,
                           thumbHasAlpha);
    } else {
        const auto stampIt = m_assetStamps.find(node.path);
        const bool pending = stampIt != m_assetStamps.end() &&
                             m_thumbnailQueue.IsPending(node.path, stampIt->second);
        DrawKindBadge(drawList, node.kind, imageMin, imageBoxSize, pending);
    }

    const float textY = imageMin.y + imageBoxSize + 4.0f;
    const std::string displayName = TruncateTextToWidth(node.name, tileWidth - 8.0f);
    const ImVec2 nameSize = ImGui::CalcTextSize(displayName.c_str());
    drawList->AddText({tileMin.x + (tileWidth - nameSize.x) * 0.5f, textY},
                      IM_COL32(230, 233, 240, 255), displayName.c_str());
    if (showPath) {
        // 検索中は、どのフォルダのアセットか分かるよう親フォルダのパスを出す。
        const std::string parentPath =
            TruncateTextToWidth(AssetParentPath(node.path), tileWidth - 8.0f);
        const ImVec2 pathSize = ImGui::CalcTextSize(parentPath.c_str());
        drawList->AddText({tileMin.x + (tileWidth - pathSize.x) * 0.5f,
                           textY + ImGui::GetTextLineHeight()},
                          IM_COL32(160, 165, 180, 255), parentPath.c_str());
    } else {
        const char* kindLabel = AssetKindLabel(node.kind);
        const ImVec2 kindSize = ImGui::CalcTextSize(kindLabel);
        drawList->AddText({tileMin.x + (tileWidth - kindSize.x) * 0.5f,
                           textY + ImGui::GetTextLineHeight()},
                          ImGui::GetColorU32(AssetKindColor(node.kind)), kindLabel);
    }

    HandleAssetItemInteraction(node);
    ImGui::PopID();
}

ID3D11ShaderResourceView* EditorScene::GetOrRequestThumbnailView(const AssetTreeNode& node,
                                                                  std::uint32_t& outWidth,
                                                                  std::uint32_t& outHeight,
                                                                  bool& outHasAlpha) {
    outWidth = 0;
    outHeight = 0;
    outHasAlpha = false;
    if (!AssetHasThumbnail(node.kind)) {
        return nullptr;
    }
    const auto stampIt = m_assetStamps.find(node.path);
    if (stampIt == m_assetStamps.end()) {
        return nullptr;
    }
    const auto thumbIt = m_thumbnails.find(node.path);
    if (thumbIt != m_thumbnails.end() && m_thumbnailQueue.IsReady(node.path, stampIt->second)) {
        outWidth = thumbIt->second.width;
        outHeight = thumbIt->second.height;
        outHasAlpha = thumbIt->second.hasAlpha;
        return thumbIt->second.useModelTarget
                   ? thumbIt->second.modelTarget.shaderResourceView.Get()
                   : thumbIt->second.texture.GetView();
    }
    m_thumbnailQueue.Request(node.path, stampIt->second);
    return nullptr;
}

void EditorScene::ProcessThumbnailQueue() {
    constexpr int kMaxGenerationsPerFrame = 2;
    bool generatedModel = false;
    for (int generated = 0; generated < kMaxGenerationsPerFrame; ++generated) {
        const std::optional<ThumbnailRequest> request = m_thumbnailQueue.TakeNext();
        if (!request) {
            break;
        }
        AssetThumbnail thumbnail;
        const ThumbnailGenerateResult result = GenerateThumbnail(request->path, thumbnail);
        if (result == ThumbnailGenerateResult::Pending) {
            // 非同期デコード待ち。失敗として確定せず、次フレーム以降に再試行する。
            // 待ち行列の後ろへ回し、他のサムネイル生成を止めない。
            m_thumbnailQueue.Requeue(request->path);
            continue;
        }
        const bool succeeded = result == ThumbnailGenerateResult::Succeeded;
        const auto stampIt = m_assetStamps.find(request->path);
        const ThumbnailFileStamp currentStamp =
            stampIt != m_assetStamps.end() ? stampIt->second : ThumbnailFileStamp{};
        if (m_thumbnailQueue.Complete(request->path, request->stamp, succeeded, currentStamp) &&
            succeeded) {
            m_thumbnails[request->path] = std::move(thumbnail);
        }
        const AssetKind generatedKind = ClassifyAssetPath(request->path);
        if (generatedKind == AssetKind::Model || generatedKind == AssetKind::Prefab) {
            generatedModel = true;
            break; // モデル生成は重いため1フレームに1件まで（プレハブのモデル描画も含む）
        }
    }
    if (generatedModel) {
        // サムネイル描画で切り替えた出力先をバックバッファへ戻す。
        m_engine->GetGraphics().BindBackBuffer();
    }
}

EditorScene::ThumbnailGenerateResult EditorScene::GenerateThumbnail(
    const std::string& relativePath, AssetThumbnail& out) {
    namespace fs = std::filesystem;
    constexpr std::uint32_t kThumbnailTextureSize = 128;
    const AssetKind kind = ClassifyAssetPath(relativePath);
    const fs::path fullPath = fs::path(GetProjectDirectory()) /
                              fs::path(std::u8string(relativePath.begin(), relativePath.end()));
    Graphics::GraphicsDevice& graphics = m_engine->GetGraphics();

    if (kind == AssetKind::Texture) {
        // 大きな画像のデコードで固まらないよう、デコードは非同期に行い
        // 完了後にGPUへ送る。完了までは Pending を返して再試行する。
        const std::string key = "thumb:" + relativePath;
        m_thumbnailDecoder.Request(key, fullPath.wstring(), kThumbnailTextureSize);
        const Graphics::AsyncImageDecoder::State state = m_thumbnailDecoder.GetState(key);
        if (state == Graphics::AsyncImageDecoder::State::Failed) {
            m_thumbnailDecoder.Forget(key);
            return ThumbnailGenerateResult::Failed;
        }
        if (state != Graphics::AsyncImageDecoder::State::Ready) {
            return ThumbnailGenerateResult::Pending;
        }
        Graphics::DecodedImage image;
        if (!m_thumbnailDecoder.Take(key, image) ||
            !out.texture.CreateFromPixels(graphics.GetDevice(), image.rgbaPixels.data(),
                                          image.width, image.height)) {
            return ThumbnailGenerateResult::Failed;
        }
        out.width = out.texture.GetWidth();
        out.height = out.texture.GetHeight();
        out.hasAlpha = out.texture.HasAlpha();
        return out.texture.GetView() != nullptr ? ThumbnailGenerateResult::Succeeded
                                                 : ThumbnailGenerateResult::Failed;
    }
    if (kind == AssetKind::Font) {
        Engine::Font font;
        if (!font.LoadFromFile(fullPath)) {
            return ThumbnailGenerateResult::Failed;
        }
        std::vector<std::uint8_t> pixels;
        if (!font.RenderTextPixels("Aa\xE3\x81\x82", kThumbnailTextureSize, kThumbnailTextureSize,
                                   {0.16f, 0.18f, 0.22f, 1.0f}, {0.95f, 0.96f, 0.98f, 1.0f},
                                   pixels)) {
            return ThumbnailGenerateResult::Failed;
        }
        if (!out.texture.CreateFromPixels(graphics.GetDevice(), pixels.data(),
                                          kThumbnailTextureSize, kThumbnailTextureSize)) {
            return ThumbnailGenerateResult::Failed;
        }
        out.width = kThumbnailTextureSize;
        out.height = kThumbnailTextureSize;
        out.hasAlpha = false;
        return ThumbnailGenerateResult::Succeeded;
    }
    if (kind == AssetKind::Prefab) {
        // モデルを持つプレハブは、そのモデルのプレビューをサムネイルにする。
        // モデルが無いプレハブ（プリミティブ等）は種類バッジ表示に任せる。
        std::string prefabJson;
        if (!LoadPrefabText(relativePath, prefabJson)) {
            return ThumbnailGenerateResult::Failed;
        }
        Engine::Scene prefabScene;
        if (!prefabScene.Deserialize(prefabJson)) {
            return ThumbnailGenerateResult::Failed;
        }
        std::string modelPath;
        for (const Engine::Entity& entity : prefabScene.GetEntities()) {
            if (entity.meshRenderer && !entity.meshRenderer->modelPath.empty()) {
                modelPath = entity.meshRenderer->modelPath;
                break;
            }
        }
        if (modelPath.empty()) {
            return ThumbnailGenerateResult::Failed;
        }
        if (!graphics.CreateRenderTarget(out.modelTarget, kThumbnailTextureSize,
                                         kThumbnailTextureSize)) {
            return ThumbnailGenerateResult::Failed;
        }
        if (!m_sceneRenderer.RenderModelThumbnail(modelPath, out.modelTarget)) {
            return ThumbnailGenerateResult::Failed;
        }
        out.useModelTarget = true;
        out.width = kThumbnailTextureSize;
        out.height = kThumbnailTextureSize;
        out.hasAlpha = false;
        return out.modelTarget.shaderResourceView != nullptr
                   ? ThumbnailGenerateResult::Succeeded
                   : ThumbnailGenerateResult::Failed;
    }
    if (kind == AssetKind::Model) {
        if (!graphics.CreateRenderTarget(out.modelTarget, kThumbnailTextureSize,
                                         kThumbnailTextureSize)) {
            return ThumbnailGenerateResult::Failed;
        }
        if (!m_sceneRenderer.RenderModelThumbnail(relativePath, out.modelTarget)) {
            return ThumbnailGenerateResult::Failed;
        }
        out.useModelTarget = true;
        out.width = kThumbnailTextureSize;
        out.height = kThumbnailTextureSize;
        out.hasAlpha = false;
        return out.modelTarget.shaderResourceView != nullptr
                   ? ThumbnailGenerateResult::Succeeded
                   : ThumbnailGenerateResult::Failed;
    }
    return ThumbnailGenerateResult::Failed;
}

bool EditorScene::DrawInspectorSection(InspectorSection section, const char* label,
                                       bool removable, bool& removeClicked) {
    removeClicked = false;
    const int key = static_cast<int>(section);
    const bool open = m_closedInspectorSections.find(key) == m_closedInspectorSections.end();
    // ヘッダー行の右端に Remove ボタンを重ねられるようにする。
    ImGui::SetNextItemAllowOverlap();
    ImGui::SetNextItemOpen(open, ImGuiCond_Always);
    const bool nowOpen = ImGui::CollapsingHeader(label);
    // ツールチップ表示で直前項目が変わる前に、開閉トグルの判定を済ませる。
    const bool toggledOpen = ImGui::IsItemToggledOpen();
    // 見出しにカーソルを乗せると、その欄の役割を説明する。
    switch (section) {
    case InspectorSection::Transform: ItemTip(kTipSectionTransform); break;
    case InspectorSection::Prefab: ItemTip(kTipSectionPrefab); break;
    case InspectorSection::MeshRenderer: ItemTip(kTipSectionMeshRenderer); break;
    case InspectorSection::SpriteRenderer: ItemTip(kTipSectionSpriteRenderer); break;
    case InspectorSection::TextRenderer: ItemTip(kTipSectionTextRenderer); break;
    case InspectorSection::AudioSource: ItemTip(kTipSectionAudioSource); break;
    case InspectorSection::ParticleEmitter: ItemTip(kTipSectionParticleEmitter); break;
    case InspectorSection::Animator: ItemTip(kTipSectionAnimator); break;
    case InspectorSection::Light: ItemTip(kTipSectionLight); break;
    case InspectorSection::Camera: ItemTip(kTipSectionCamera); break;
    case InspectorSection::Rotator: ItemTip(kTipSectionRotator); break;
    case InspectorSection::Collider: ItemTip(kTipSectionCollider); break;
    case InspectorSection::Rigidbody: ItemTip(kTipSectionRigidbody); break;
    case InspectorSection::Script: ItemTip(kTipSectionScript); break;
    case InspectorSection::UiElement: ItemTip(kTipSectionUiElement); break;
    case InspectorSection::Count: break;
    }
    if (toggledOpen) {
        if (nowOpen) {
            m_closedInspectorSections.erase(key);
        } else {
            m_closedInspectorSections.insert(key);
        }
    }
    if (removable) {
        const float buttonWidth =
            ImGui::CalcTextSize("Remove").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - buttonWidth);
        ImGui::PushID(key);
        // コンポーネント削除は構造変更のためPlay中は無効化する。
        ImGui::BeginDisabled(m_playing);
        if (ImGui::SmallButton("Remove")) {
            removeClicked = true;
        }
        StructuralItemTip(m_playing, kTipRemoveComponent);
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    return nowOpen && !removeClicked;
}

void EditorScene::UpdateAnimationPreviewStopConditions() {
    const Engine::AnimationSystem::PreviewInfo& preview = m_animationSystem.GetPreview();
    if (!preview.active) {
        return;
    }
    // Play開始・選択解除・別エンティティ選択・対象消失・モーション参照の
    // 変更（Inspector編集やUndoでプレビュー対象が設定から外れた場合）で止める。
    const Engine::Entity* entity = m_scene.FindEntity(preview.entityId);
    if (m_playing || !entity || !entity->animator ||
        PrimarySelectedId() != preview.entityId ||
        !m_animationSystem.IsPreviewValidForAnimator(*entity->animator)) {
        m_animationSystem.StopPreview();
    }
}

void EditorScene::DrawAnimationPreviewControls(Engine::Entity& entity) {
    // Playせずにモーションを再生確認するプレビュー欄。
    // 操作は AnimationSystem のプレビュー状態だけを変え、シーンデータ
    // （AnimatorComponent 等）へは書かないため、未保存・Undoに影響しない。
    const Engine::AnimatorComponent& animator = *entity.animator;
    ImGui::Separator();
    ImGui::TextUnformatted("Animation Preview");

    // プレビュー対象の一覧（ステートマシン使用時はステート、無ければクリップ）。
    struct PreviewEntry {
        std::string label;
        std::string motionPath;
        std::string clipName;
    };
    std::vector<PreviewEntry> entries;
    if (animator.HasStateMachine()) {
        for (const Engine::AnimationState& state : animator.states) {
            const std::string motionPath =
                state.motionPath.empty() ? animator.motionPath : state.motionPath;
            // クリップ名は通常再生と同じ解決（空・実在しない名前は先頭
            // クリップ）で解決する（プレビュー側の解決済みクリップ名と
            // 照合でき、実在しない名前のステートでも即停止しないため）。
            const std::string clipName =
                m_animationSystem.ResolvePreviewClipName(motionPath, state.clipName);
            entries.push_back({state.name, motionPath, clipName});
        }
    } else if (!animator.motionPath.empty()) {
        for (const std::string& clipName :
             m_animationSystem.GetMotionClipNames(animator.motionPath)) {
            entries.push_back({clipName, animator.motionPath, clipName});
        }
    }
    if (entries.empty()) {
        ImGui::TextDisabled("No motion to preview.");
        return;
    }

    const Engine::AnimationSystem::PreviewInfo& preview = m_animationSystem.GetPreview();
    bool previewActive = m_animationSystem.IsPreviewActiveFor(entity.id);
    // プレビュー中のモーションが一覧から消えた（モーション変更等）場合は止める。
    if (previewActive) {
        bool found = false;
        for (const PreviewEntry& entry : entries) {
            if (entry.motionPath == preview.motionPath &&
                entry.clipName == preview.clipName) {
                found = true;
                break;
            }
        }
        if (!found) {
            m_animationSystem.StopPreview();
            previewActive = false;
        }
    }

    // 現在の選択（プレビュー中はプレビューの対象、無ければUI側の保持値）。
    int selectedIndex = 0;
    const std::string& wantMotion =
        previewActive ? preview.motionPath : m_previewMotionPath;
    const std::string& wantClip = previewActive ? preview.clipName : m_previewClipName;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].motionPath == wantMotion && entries[i].clipName == wantClip) {
            selectedIndex = static_cast<int>(i);
            break;
        }
    }
    if (ImGui::BeginCombo("Preview Motion", entries[selectedIndex].label.c_str())) {
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (ImGui::Selectable(entries[i].label.c_str(),
                                  static_cast<int>(i) == selectedIndex)) {
                m_previewMotionPath = entries[i].motionPath;
                m_previewClipName = entries[i].clipName;
                if (previewActive) {
                    m_animationSystem.SetPreviewClip(entries[i].motionPath,
                                                     entries[i].clipName);
                }
            }
        }
        ImGui::EndCombo();
    }
    ItemTip(kTipPreviewMotion);
    const PreviewEntry& selected = entries[selectedIndex];

    bool previewPlaying = previewActive && preview.playing;
    if (ImGui::Button(previewPlaying ? "Pause Preview" : "Play Preview")) {
        if (!previewActive) {
            if (m_animationSystem.StartPreview(entity.id, selected.motionPath,
                                               selected.clipName)) {
                m_animationSystem.SetPreviewLoop(m_previewLoop);
                m_animationSystem.SetPreviewSpeed(m_previewSpeed);
                // 実効速度（クランプ後）をUI側へ反映し、表示と実際を揃える。
                m_previewSpeed = m_animationSystem.GetPreview().speed;
                m_previewMotionPath = selected.motionPath;
                m_previewClipName = selected.clipName;
            }
        } else {
            m_animationSystem.SetPreviewPlaying(!preview.playing);
        }
    }
    ItemTip(kTipPreviewPlayPause);
    ImGui::SameLine();
    if (ImGui::Button("Stop Preview")) {
        m_animationSystem.StopPreview();
    }
    ItemTip(kTipPreviewStop);
    // ボタン操作で変わったプレビュー状態を同一フレームの表示へ反映する。
    previewActive = m_animationSystem.IsPreviewActiveFor(entity.id);
    previewPlaying = previewActive && m_animationSystem.GetPreview().playing;
    ImGui::SameLine();
    ImGui::TextUnformatted(previewActive ? (previewPlaying ? "Previewing"
                                                            : "Preview paused")
                                         : "Preview off");

    const float duration =
        previewActive ? preview.duration
                      : m_animationSystem.GetMotionClipDuration(selected.motionPath,
                                                               selected.clipName);
    float seekTime = previewActive ? preview.time : 0.0f;
    if (SliderFloatField("Preview Time", &seekTime, 0.0f,
                         std::max(duration, 0.001f), "%.2f s")) {
        if (!previewActive) {
            // シーク操作で一時停止状態のプレビューを開始する。
            if (m_animationSystem.StartPreview(entity.id, selected.motionPath,
                                               selected.clipName)) {
                m_animationSystem.SetPreviewLoop(m_previewLoop);
                m_animationSystem.SetPreviewSpeed(m_previewSpeed);
                m_previewSpeed = m_animationSystem.GetPreview().speed;
                m_animationSystem.SetPreviewPlaying(false);
                m_previewMotionPath = selected.motionPath;
                m_previewClipName = selected.clipName;
            }
        }
        m_animationSystem.SetPreviewTime(seekTime);
    }
    NumericItemTip(kTipPreviewTime);
    ImGui::Text("%.2f / %.2f s", seekTime, duration);
    if (ImGui::Checkbox("Preview Loop", &m_previewLoop) && previewActive) {
        m_animationSystem.SetPreviewLoop(m_previewLoop);
    }
    ItemTip(kTipPreviewLoop);
    ImGui::SameLine();
    if (SliderFloatField("Preview Speed", &m_previewSpeed, 0.1f, 2.0f, "%.2fx") &&
        previewActive) {
        m_animationSystem.SetPreviewSpeed(m_previewSpeed);
        // 直接入力の範囲外値（100など）は実効速度へ寄せて表示と揃える。
        m_previewSpeed = m_animationSystem.GetPreview().speed;
    }
    NumericItemTip(kTipPreviewSpeed);
}

bool EditorScene::DrawTextureSlotField(const char* id, const char* label, std::string& path,
                                       const char* tooltip) {
    bool changed = false;
    ImGui::PushID(id);
    const std::string buttonLabel =
        path.empty() ? "(Drop texture / Click to select)" : path;
    if (ImGui::Button(buttonLabel.c_str())) {
        const std::wstring chosen = ShowFileDialog(m_engine->GetWindow().GetHandle(), false,
                                                   DialogKind::Texture, L"");
        if (!chosen.empty()) {
            const std::string relative = ImportAssetFile(chosen);
            if (!relative.empty()) {
                path = relative;
                changed = true;
            }
        }
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
            const std::string dropped(static_cast<const char*>(payload->Data),
                                      static_cast<std::size_t>(payload->DataSize - 1));
            if (IsTexturePath(dropped)) {
                path = dropped;
                changed = true;
            }
        }
        ImGui::EndDragDropTarget();
    }
    ItemTip(tooltip);
    ImGui::SameLine();
    ImGui::TextUnformatted(label);
    ItemTip(tooltip); // ラベル側ホバーでも説明を出す
    if (!path.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Clear")) {
            path.clear();
            changed = true;
        }
        ItemTip(kTipTextureSlotClear);
    }
    ImGui::PopID();
    return changed;
}

void EditorScene::AssignMaterialToSelection(const std::string& path) {
    for (std::uint32_t id : m_selectedIds) {
        Engine::Entity* selected = m_scene.FindEntity(id);
        if (selected && selected->meshRenderer) {
            selected->meshRenderer->materialPath = path;
        }
    }
}

void EditorScene::CreateMaterialFromSelection() {
    namespace fs = std::filesystem;
    if (m_playing) {
        return;
    }
    Engine::Entity* entity = m_scene.FindEntity(PrimarySelectedId());
    if (!entity || !entity->meshRenderer) {
        return;
    }
    // 現在のインライン値をマテリアルアセットへ写す。モデル側の
    // サブメッシュ毎の値は写らない（上書き値だけが対象）。
    const Engine::MeshRendererComponent& mesh = *entity->meshRenderer;
    Engine::MaterialData data;
    data.baseColor = mesh.color;
    data.baseColorTexturePath = mesh.checkerTexture ? std::string{} : mesh.texturePath;
    data.normalTexturePath = mesh.normalTexturePath;
    data.normalScale = mesh.materialNormalScale >= 0.0f ? mesh.materialNormalScale : 1.0f;
    data.roughness = mesh.materialRoughness >= 0.0f ? mesh.materialRoughness : 0.5f;
    data.roughnessTexturePath = mesh.roughnessTexturePath;
    data.metallic = mesh.materialMetallic >= 0.0f ? mesh.materialMetallic : 0.0f;
    data.metallicTexturePath = mesh.metallicTexturePath;
    data.ambientOcclusion =
        mesh.materialAmbientOcclusion >= 0.0f ? mesh.materialAmbientOcclusion : 1.0f;
    data.ambientOcclusionTexturePath = mesh.ambientOcclusionTexturePath;
    data.emissiveColor = mesh.emissiveColor;
    data.emissiveIntensity = mesh.emissiveIntensity;
    data.emissiveTexturePath = mesh.emissiveTexturePath;

    const fs::path projectDir(GetProjectDirectory());
    const std::wstring defaultName = SanitizeFileName(entity->name) + L".material.json";
    const std::wstring chosen = ShowFileDialog(m_engine->GetWindow().GetHandle(), true,
                                               DialogKind::Material, defaultName,
                                               (projectDir / L"assets").wstring());
    if (chosen.empty()) {
        return;
    }
    fs::path destination(chosen);
    if (!AssetPathHasExtension(WideToUtf8(destination.generic_wstring()), ".material.json")) {
        destination += L".material.json";
    }
    std::string relative;
    std::string normalized;
    if (!TryMakeProjectRelativePath(destination, projectDir, relative) ||
        !NormalizeProjectRelativePath(relative, normalized) ||
        !IsUnderAssetsDirectory(normalized)) {
        ShowResult("Create Material Failed",
                   "Materials must be saved under the project's assets folder.");
        return;
    }
    EnsureMaterialEditCallbacks();
    Engine::MaterialData baseline;
    bool isNewTracking = false;
    if (!m_materialEdit.CreateMaterial(normalized, data, baseline, isNewTracking)) {
        ShowResult("Create Material Failed", "Could not write the material file.");
        return;
    }
    if (isNewTracking) {
        m_undoHistory.TransformAuxiliary([&normalized, &baseline](std::string& auxiliary) {
            auxiliary =
                MaterialEditSession::InsertBaseline(auxiliary, normalized, baseline);
        });
    }
    AssignMaterialToSelection(normalized);
    m_sceneRenderer.ForgetAsset(normalized);
    m_cachedAssetPaths.clear(); // Projectパネルの再構築
    Core::LogInfo("Editor: material created: " + normalized);
}

void EditorScene::DrawImportSettingsSection() {
    if (m_selectedAssetPath.empty()) {
        m_importSettings.loaded = false;
        m_importSettings.assetPath.clear();
        return;
    }
    const AssetKind kind = ClassifyAssetPath(m_selectedAssetPath);
    if (kind != AssetKind::Texture && kind != AssetKind::Model) {
        return;
    }
    // 選択が変わったら設定を読み直す。
    if (!m_importSettings.loaded || m_importSettings.assetPath != m_selectedAssetPath) {
        m_importSettings.assetPath = m_selectedAssetPath;
        m_importSettings.texture =
            Engine::LoadTextureImportSettings(GetProjectDirectory(), m_selectedAssetPath);
        m_importSettings.model =
            Engine::LoadModelImportSettings(GetProjectDirectory(), m_selectedAssetPath);
        m_importSettings.loaded = true;
        m_importSettings.dirty = false;
    }

    if (!ImGui::CollapsingHeader("Import Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    ItemTip(kTipImportSettingsHeader);
    ImGui::TextWrapped("%s", m_selectedAssetPath.c_str());

    bool changed = false;
    if (kind == AssetKind::Texture) {
        changed = DrawTextureImportSettingsFields(m_importSettings.texture, m_playing);
    } else {
        changed = DrawModelImportSettingsFields(m_importSettings.model, m_playing);
    }
    if (changed) {
        m_importSettings.dirty = true;
    }

    ImGui::BeginDisabled(m_playing || !m_importSettings.dirty);
    if (ImGui::Button("Apply & Reimport")) {
        ApplyImportSettings();
    }
    ImGui::EndDisabled();
    ItemTipWithReason(m_playing, kTipImportApply, kTipImportPlayReason);
    if (m_importSettings.dirty && !m_playing) {
        ImGui::SameLine();
        ImGui::TextUnformatted("(unsaved changes)");
    }
    ImGui::Separator();
}

void EditorScene::ApplyImportSettings() {
    if (!m_importSettings.loaded || m_importSettings.assetPath.empty()) {
        return;
    }
    const AssetKind kind = ClassifyAssetPath(m_importSettings.assetPath);
    bool saved = false;
    if (kind == AssetKind::Texture) {
        saved = Engine::SaveTextureImportSettings(GetProjectDirectory(),
                                                  m_importSettings.assetPath,
                                                  m_importSettings.texture);
    } else if (kind == AssetKind::Model) {
        saved = Engine::SaveModelImportSettings(GetProjectDirectory(),
                                                m_importSettings.assetPath,
                                                m_importSettings.model);
    }
    if (!saved) {
        Core::LogWarning("Editor: failed to save import settings for " +
                         m_importSettings.assetPath);
        return;
    }
    m_importSettings.dirty = false;
    // キャッシュを捨てて新しい設定で再インポートさせる。
    m_sceneRenderer.ForgetAsset(m_importSettings.assetPath);
    if (kind == AssetKind::Texture) {
        m_thumbnailQueue.Invalidate(m_importSettings.assetPath);
    }
    Core::LogInfo("Editor: reimported " + m_importSettings.assetPath);
}

void EditorScene::DrawInspectorPanel() {
    ImGui::Begin("Inspector");
    if (m_playing) {
        // Play中であることと、変更がStopで破棄されることを明示する。
        if (m_paused) {
            ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f}, "Paused");
            ImGui::TextWrapped(
                "Simulation is paused. Value edits apply on the next step or resume "
                "and are discarded on Stop. "
                "Use Copy to Edit Scene to keep the selected values.");
        } else {
            ImGui::TextColored({0.4f, 1.0f, 0.5f, 1.0f}, "Playing");
            ImGui::TextWrapped(
                "Value edits apply immediately and are discarded on Stop. "
                "Use Copy to Edit Scene to keep the selected values.");
        }
        const bool canCopy = CanCopyToEditScene() && !m_selectedIds.empty();
        ImGui::BeginDisabled(!canCopy);
        if (ImGui::Button("Copy to Edit Scene")) {
            CopySelectionToEditScene();
        }
        ImGui::EndDisabled();
        if (canCopy) {
            ItemTip(kTipCopyToEditScene);
        } else if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::SetTooltip(
                m_selectedIds.empty()
                    ? "値をコピーするエンティティを選択してください。"
                    : "シーン遷移後は使えません（編集用シーンはPlay開始時のシーンです）。");
        }
        ImGui::Separator();
    }
    // Projectパネルでテクスチャ/モデルを選択している場合は、
    // インポート設定欄をInspectorの先頭に出す。
    DrawImportSettingsSection();
    Engine::Entity* entity = m_scene.FindEntity(PrimarySelectedId());
    if (!entity) {
        ImGui::TextDisabled("No entity selected");
        ImGui::TextDisabled("Click an entity in the viewport or hierarchy.");
        // シーン全体の設定（スカイボックス）。選択が無いときだけ出す。
        // Play中も編集でき、変更はStopで破棄される（他の値編集と同じ扱い）。
        ImGui::Separator();
        ImGui::Text("Scene");
        ImGui::TextDisabled("Sky (background)");
        ItemTip(kTipSceneSkyHeader);
        SkyInspectorCallbacks skyCallbacks;
        skyCallbacks.pickTexture = [this]() {
            const std::wstring path = ShowFileDialog(m_engine->GetWindow().GetHandle(),
                                                     false, DialogKind::Texture, L"");
            return path.empty() ? std::string{} : ImportAssetFile(path);
        };
        skyCallbacks.isTexturePath = [](const std::string& path) {
            return IsTexturePath(path);
        };
        DrawSkyInspectorFields(m_scene.sky, skyCallbacks);
        ImGui::Separator();
        ImGui::TextDisabled("Environment Lighting");
        ItemTip(kTipSceneIblHeader);
        DrawIblInspectorFields(m_scene.ibl);
        ImGui::Separator();
        ImGui::TextDisabled("Post Process (HDR)");
        ItemTip(kTipScenePostHeader);
        DrawPostProcessInspectorFields(m_scene.postProcess);
        ImGui::Separator();
        ImGui::TextDisabled("Fog");
        ItemTip(kTipSceneFogHeader);
        DrawFogInspectorFields(m_scene.fog);
        ImGui::End();
        return;
    }

    // 複数選択時はTransformの相対変化だけを編集できるようにする。
    if (m_selectedIds.size() > 1) {
        ImGui::Text("%zu entities selected", m_selectedIds.size());
        for (std::uint32_t id : m_selectedIds) {
            if (const Engine::Entity* selected = m_scene.FindEntity(id)) {
                ImGui::BulletText("%s", selected->name.c_str());
            }
        }
        ImGui::Separator();
        ImGui::TextDisabled("Transform edits apply as a delta to all selected roots.");
        ImGui::TextDisabled("Select a single entity to edit its components.");

        const std::vector<std::uint32_t> roots = SelectionRoots();
        bool removeTransform = false; // Transformは外せないため使わない
        if (DrawInspectorSection(InspectorSection::Transform, "Transform", false,
                                 removeTransform)) {
            // 表示基準のルート（主選択がルートでない場合はその祖先ルート）の値を
            // 表示し、ドラッグ開始値からのデルタを全ルートへ適用する。
            // 開始値から計算するため、ドラッグを往復しても値がドリフトしない。
            // ルート間で食い違う成分は "-" 表示（MixedValue）にする。
            std::unordered_map<std::uint32_t, std::uint32_t> parentById;
            parentById.reserve(m_scene.GetEntities().size());
            for (const Engine::Entity& candidate : m_scene.GetEntities()) {
                parentById[candidate.id] = candidate.parentId;
            }
            const std::uint32_t baseId = FindSelectionRootOf(entity->id, roots, parentById);
            const Engine::Entity* baseEntity = m_scene.FindEntity(baseId);
            if (baseEntity) {
                const auto componentsMixed = [&](const auto& getComponent) {
                    std::array<bool, 3> mixed = {false, false, false};
                    for (std::uint32_t id : roots) {
                        if (const Engine::Entity* target = m_scene.FindEntity(id)) {
                            const Core::Vec3 value = getComponent(target->transform);
                            const Core::Vec3 base = getComponent(baseEntity->transform);
                            mixed[0] = mixed[0] || std::abs(value.x - base.x) > 1e-6f;
                            mixed[1] = mixed[1] || std::abs(value.y - base.y) > 1e-6f;
                            mixed[2] = mixed[2] || std::abs(value.z - base.z) > 1e-6f;
                        }
                    }
                    return mixed;
                };
                const std::array<bool, 3> positionMixed = componentsMixed(
                    [](const Engine::TransformComponent& t) { return t.position; });
                const std::array<bool, 3> rotationMixed = componentsMixed(
                    [](const Engine::TransformComponent& t) { return t.rotation; });
                const std::array<bool, 3> scaleMixed =
                    componentsMixed([](const Engine::TransformComponent& t) { return t.scale; });

                // 選択が変わっていたら古いセッションを破棄する。
                if (m_multiDragSession.active && !m_multiDragSession.MatchesRoots(roots)) {
                    m_multiDragSession.End();
                }
                // 表示値: セッション中は保持した表示値、それ以外は基準ルートの現在値。
                float position[3];
                float rotationDeg[3];
                float scale[3];
                if (m_multiDragSession.active) {
                    position[0] = m_multiDragSession.displayPosition[0];
                    position[1] = m_multiDragSession.displayPosition[1];
                    position[2] = m_multiDragSession.displayPosition[2];
                    rotationDeg[0] = m_multiDragSession.displayRotationDeg[0];
                    rotationDeg[1] = m_multiDragSession.displayRotationDeg[1];
                    rotationDeg[2] = m_multiDragSession.displayRotationDeg[2];
                    scale[0] = m_multiDragSession.displayScale[0];
                    scale[1] = m_multiDragSession.displayScale[1];
                    scale[2] = m_multiDragSession.displayScale[2];
                } else {
                    position[0] = baseEntity->transform.position.x;
                    position[1] = baseEntity->transform.position.y;
                    position[2] = baseEntity->transform.position.z;
                    rotationDeg[0] = baseEntity->transform.rotation.x * kRadToDeg;
                    rotationDeg[1] = baseEntity->transform.rotation.y * kRadToDeg;
                    rotationDeg[2] = baseEntity->transform.rotation.z * kRadToDeg;
                    scale[0] = baseEntity->transform.scale.x;
                    scale[1] = baseEntity->transform.scale.y;
                    scale[2] = baseEntity->transform.scale.z;
                }
                const bool positionChanged =
                    DragFloat3MixedField("Position", position, positionMixed, 0.05f, 0.0f, 0.0f);
                NumericItemTip(kTipTransformPosition);
                const bool rotationChanged =
                    DragFloat3MixedField("Rotation", rotationDeg, rotationMixed, 0.5f, 0.0f, 0.0f);
                NumericItemTip(kTipTransformRotation);
                const bool scaleChanged =
                    DragFloat3MixedField("Scale", scale, scaleMixed, 0.02f, 0.01f, 100.0f);
                NumericItemTip(kTipTransformScale);
                if (positionChanged || rotationChanged || scaleChanged) {
                    if (!m_multiDragSession.active) {
                        // 変化した最初のフレームで開始値を控える（適用前の現在値）。
                        std::vector<MultiTransformDragSession::RootStart> starts;
                        starts.reserve(roots.size());
                        for (std::uint32_t id : roots) {
                            if (const Engine::Entity* target = m_scene.FindEntity(id)) {
                                starts.push_back(MultiTransformDragSession::RootStart{
                                    id, target->transform.position, target->transform.rotation,
                                    target->transform.scale});
                            }
                        }
                        m_multiDragSession.Begin(baseId, starts, baseEntity->transform.position,
                                                 baseEntity->transform.rotation,
                                                 baseEntity->transform.scale);
                    }
                    m_multiDragSession.displayPosition[0] = position[0];
                    m_multiDragSession.displayPosition[1] = position[1];
                    m_multiDragSession.displayPosition[2] = position[2];
                    m_multiDragSession.displayRotationDeg[0] = rotationDeg[0];
                    m_multiDragSession.displayRotationDeg[1] = rotationDeg[1];
                    m_multiDragSession.displayRotationDeg[2] = rotationDeg[2];
                    m_multiDragSession.displayScale[0] = scale[0];
                    m_multiDragSession.displayScale[1] = scale[1];
                    m_multiDragSession.displayScale[2] = scale[2];
                    for (const MultiTransformDragSession::RootStart& start :
                         m_multiDragSession.roots) {
                        if (Engine::Entity* target = m_scene.FindEntity(start.id)) {
                            target->transform.position = m_multiDragSession.PositionFor(start);
                            target->transform.rotation = m_multiDragSession.RotationFor(start);
                            target->transform.scale = m_multiDragSession.ScaleFor(start);
                        }
                    }
                }
                // 操作が終わったらセッションを閉じる（Undo確定はCommitUndoIfChanged側）。
                if (!ImGui::IsAnyItemActive()) {
                    m_multiDragSession.End();
                }
            }
        }
        ImGui::Separator();
        ImGui::BeginDisabled(m_playing);
        if (ImGui::Button("Duplicate Selected")) {
            DuplicateSelected();
        }
        StructuralItemTip(m_playing, kTipMenuDuplicate);
        ImGui::SameLine();
        if (ImGui::Button("Delete Selected")) {
            DeleteSelection();
        }
        StructuralItemTip(m_playing, kTipMenuDelete);
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }

    // 名前。改名時は名前参照のIK対象も追随させる。
    // 名前と親は参照・構造に関わるためPlay中は変更できない。
    // 編集中はローカルバッファに保持し、確定時（Enter・フォーカス喪失）
    // だけ改名する。キー入力ごとに改名すると、改名の一意化と組み合わさって
    // 入力途中で名前が変わりうるため。
    if (m_nameEditActive && m_nameEditEntityId != entity->id) {
        // 選択が変わった場合は、前のエンティティの未確定編集を確定してから切り替える
        // （Play中は名前変更が構造変更のため確定しない）。
        if (!m_playing) {
            if (Engine::Entity* previous = m_scene.FindEntity(m_nameEditEntityId)) {
                if (m_nameEditBuffer[0] != '\0' && previous->name != m_nameEditBuffer) {
                    m_scene.RenameEntity(previous->id, m_nameEditBuffer);
                }
            }
        }
        m_nameEditActive = false;
    }
    if (!m_nameEditActive || m_nameEditEntityId != entity->id) {
        CopyUtf8Truncated(m_nameEditBuffer, sizeof(m_nameEditBuffer), entity->name);
        m_nameEditEntityId = entity->id;
    }
    ImGui::BeginDisabled(m_playing);
    ImGui::InputText("Name", m_nameEditBuffer, sizeof(m_nameEditBuffer));
    if (ImGui::IsItemActivated()) {
        m_nameEditActive = true;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        m_nameEditActive = false;
        if (!m_playing && m_nameEditBuffer[0] != '\0' && entity->name != m_nameEditBuffer) {
            m_scene.RenameEntity(entity->id, m_nameEditBuffer);
        }
        // 一意化で変わった名前も含め、確定後の名前へバッファを合わせる。
        CopyUtf8Truncated(m_nameEditBuffer, sizeof(m_nameEditBuffer), entity->name);
    } else if (ImGui::IsItemDeactivated()) {
        m_nameEditActive = false;
        CopyUtf8Truncated(m_nameEditBuffer, sizeof(m_nameEditBuffer), entity->name);
    }
    StructuralItemTip(m_playing, kTipInspectorName);
    ImGui::EndDisabled();

    // 親。
    const Engine::Entity* parent = m_scene.FindEntity(entity->parentId);
    ImGui::BeginDisabled(m_playing);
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
    StructuralItemTip(m_playing, kTipInspectorParent);
    ImGui::EndDisabled();

    // プレハブ欄（インスタンス選択時のみ）。
    if (const std::uint32_t prefabRootId = m_scene.FindPrefabInstanceRoot(entity->id)) {
        bool removePrefab = false; // プレハブ欄は外せないため使わない
        if (DrawInspectorSection(InspectorSection::Prefab, "Prefab", false, removePrefab)) {
            const Engine::Entity* prefabRoot = m_scene.FindEntity(prefabRootId);
            ImGui::TextDisabled("%s", prefabRoot ? prefabRoot->prefabPath.c_str() : "");
            if (prefabRootId != entity->id) {
                ImGui::TextDisabled("Part of a prefab instance.");
                if (ImGui::Button("Select Instance Root")) {
                    SetSingleSelection(prefabRootId);
                    m_selectionAnchorId = prefabRootId;
                }
                ItemTip(kTipPrefabSelectRoot);
            } else {
                // 個別の上書きは保持しない方式のため、Applyで全インスタンスが揃う。
                ImGui::TextDisabled("Apply overwrites the prefab and updates all instances.");
                ImGui::BeginDisabled(m_playing);
                if (ImGui::Button("Apply")) {
                    m_pendingPrefabAction = PrefabAction::Apply;
                    m_pendingPrefabRootId = prefabRootId;
                }
                StructuralItemTip(m_playing, kTipPrefabApply);
                ImGui::SameLine();
                if (ImGui::Button("Revert")) {
                    m_pendingPrefabAction = PrefabAction::Revert;
                    m_pendingPrefabRootId = prefabRootId;
                }
                StructuralItemTip(m_playing, kTipPrefabRevert);
                ImGui::SameLine();
                if (ImGui::Button("Unpack")) {
                    m_pendingPrefabAction = PrefabAction::Unpack;
                    m_pendingPrefabRootId = prefabRootId;
                }
                StructuralItemTip(m_playing, kTipPrefabUnpack);
                ImGui::EndDisabled();
            }
        }
    }

    // コンポーネント欄の全開閉。
    if (ImGui::Button("Expand All")) {
        m_closedInspectorSections.clear();
    }
    ItemTip(kTipInspectorExpandAll);
    ImGui::SameLine();
    if (ImGui::Button("Collapse All")) {
        for (int i = 0; i < static_cast<int>(InspectorSection::Count); ++i) {
            m_closedInspectorSections.insert(i);
        }
    }
    ItemTip(kTipInspectorCollapseAll);

    // Transform。
    bool removeTransform = false; // Transformは外せないため使わない
    if (DrawInspectorSection(InspectorSection::Transform, "Transform", false, removeTransform)) {
        DragFloat3Field("Position", &entity->transform.position.x, 0.05f);
        NumericItemTip(kTipTransformPosition);
        float rotationDeg[3] = {entity->transform.rotation.x * kRadToDeg,
                                entity->transform.rotation.y * kRadToDeg,
                                entity->transform.rotation.z * kRadToDeg};
        if (DragFloat3Field("Rotation", rotationDeg, 0.5f)) {
            entity->transform.rotation = {rotationDeg[0] * kDegToRad,
                                          rotationDeg[1] * kDegToRad,
                                          rotationDeg[2] * kDegToRad};
        }
        NumericItemTip(kTipTransformRotation);
        DragFloat3Field("Scale", &entity->transform.scale.x, 0.02f, 0.01f, 100.0f);
        NumericItemTip(kTipTransformScale);
    }

    // MeshRenderer。
    if (entity->meshRenderer) {
        bool removeMeshRenderer = false;
        if (DrawInspectorSection(InspectorSection::MeshRenderer, "Mesh Renderer", true, removeMeshRenderer)) {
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
            ItemTip(kTipMeshKind);
            if (entity->meshRenderer->mesh == Engine::MeshType::Custom) {
                const std::string modelLabel = entity->meshRenderer->modelPath.empty()
                                                   ? "(Drop .obj / .fbx / Click to select)"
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
                ItemTip(kTipMeshModel);
                ImGui::SameLine();
                ImGui::TextUnformatted("Model");
                ItemTip(kTipMeshModel); // ラベル側ホバーでも説明を出す
            }
            // マテリアルスロット（共有マテリアルアセットの割り当て）。
            {
                ImGui::PushID("MaterialSlot");
                const std::string materialLabel =
                    entity->meshRenderer->materialPath.empty()
                        ? "(Drop material / Click to select)"
                        : entity->meshRenderer->materialPath;
                if (ImGui::Button(materialLabel.c_str())) {
                    const std::wstring chosen = ShowFileDialog(
                        m_engine->GetWindow().GetHandle(), false, DialogKind::Material, L"");
                    if (!chosen.empty()) {
                        const std::string relative = ImportAssetFile(chosen);
                        if (!relative.empty() && IsMaterialPath(relative)) {
                            AssignMaterialToSelection(relative);
                        }
                    }
                }
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* payload =
                            ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                        const std::string dropped(static_cast<const char*>(payload->Data),
                                                  static_cast<std::size_t>(payload->DataSize - 1));
                        if (IsMaterialPath(dropped)) {
                            AssignMaterialToSelection(dropped);
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                ItemTip(kTipMaterialSlot);
                ImGui::SameLine();
                ImGui::TextUnformatted("Material");
                ItemTip(kTipMaterialSlot); // ラベル側ホバーでも説明を出す
                ImGui::PopID();
                ImGui::BeginDisabled(m_playing);
                if (ImGui::Button("Create Material")) {
                    CreateMaterialFromSelection();
                }
                ImGui::EndDisabled();
                ItemTipWithReason(m_playing, kTipMaterialCreate, kTipMaterialPlayReason);
                ImGui::SameLine();
                ImGui::BeginDisabled(entity->meshRenderer->materialPath.empty());
                if (ImGui::Button("Clear Material")) {
                    AssignMaterialToSelection("");
                }
                ImGui::EndDisabled();
                ItemTip(kTipMaterialClear);
            }
            const std::string assignedMaterialPath = entity->meshRenderer->materialPath;
            if (!assignedMaterialPath.empty()) {
                // マテリアルアセットの編集欄。編集中はプレビューとして
                // 参照する全エンティティへ即時反映し、確定時にファイルへ
                // 保存される。Play中はファイル保存を伴うため無効化する。
                Engine::MaterialData working;
                if (EnsureMaterialTracked(assignedMaterialPath, working)) {
                    const auto materialTip = [this](const char* tip) {
                        ItemTipWithReason(m_playing, tip, kTipMaterialPlayReason);
                    };
                    const auto materialNumericTip = [this](const char* tip) {
                        if (m_playing) {
                            ItemTipWithReason(true, tip, kTipMaterialPlayReason);
                        } else {
                            NumericItemTip(tip);
                        }
                    };
                    bool materialChanged = false;
                    ImGui::BeginDisabled(m_playing);
                    materialChanged |= ColorEdit3Field("Base Color", &working.baseColor.r);
                    materialTip(kTipMaterialBaseColor);
                    materialChanged |= DrawTextureSlotField(
                        "AssetBaseColorTexture", "Base Color Texture",
                        working.baseColorTexturePath, kTipMaterialBaseColorTexture);
                    materialChanged |= DrawTextureSlotField(
                        "AssetNormalTexture", "Normal Texture", working.normalTexturePath,
                        kTipMaterialNormalTexture);
                    materialChanged |=
                        SliderFloatField("Normal Scale", &working.normalScale, 0.0f, 4.0f);
                    materialNumericTip(kTipMaterialNormalScale);
                    materialChanged |=
                        SliderFloatField("Roughness", &working.roughness, 0.0f, 1.0f);
                    materialNumericTip(kTipMaterialRoughness);
                    materialChanged |= DrawTextureSlotField(
                        "AssetRoughnessTexture", "Roughness Texture",
                        working.roughnessTexturePath, kTipMaterialRoughnessTexture);
                    materialChanged |=
                        SliderFloatField("Metallic", &working.metallic, 0.0f, 1.0f);
                    materialNumericTip(kTipMaterialMetallic);
                    materialChanged |= DrawTextureSlotField(
                        "AssetMetallicTexture", "Metallic Texture",
                        working.metallicTexturePath, kTipMaterialMetallicTexture);
                    materialChanged |= SliderFloatField("Ambient Occlusion",
                                                          &working.ambientOcclusion, 0.0f,
                                                          1.0f);
                    materialNumericTip(kTipMaterialAmbientOcclusion);
                    materialChanged |= DrawTextureSlotField(
                        "AssetAoTexture", "AO Texture", working.ambientOcclusionTexturePath,
                        kTipMaterialAoTexture);
                    materialChanged |=
                        ColorEdit3Field("Emissive Color", &working.emissiveColor.r);
                    materialTip(kTipEmissiveColor);
                    materialChanged |= SliderFloatField("Emissive Intensity",
                                                          &working.emissiveIntensity, 0.0f,
                                                          8.0f);
                    materialNumericTip(kTipEmissiveIntensity);
                    materialChanged |= DrawTextureSlotField(
                        "AssetEmissiveTexture", "Emissive Texture",
                        working.emissiveTexturePath, kTipEmissiveTexture);
                    ImGui::EndDisabled();
                    if (m_playing) {
                        ImGui::TextDisabled(
                            "Material asset editing is disabled during Play.");
                    }
                    if (materialChanged && !m_playing) {
                        m_materialEdit.SetPreview(assignedMaterialPath, working);
                        m_sceneRenderer.SetMaterialPreview(assignedMaterialPath, working);
                    }
                } else {
                    ImGui::TextColored({1.0f, 0.6f, 0.3f, 1.0f},
                                       "Material could not be loaded.");
                    ImGui::TextDisabled("Inline values are used for rendering.");
                    ItemTip(kTipMaterialLoadFailed);
                }
            } else {
                // インライン欄（従来の値＋PBRテクスチャ上書き）。
                ColorEdit3Field("Color", &entity->meshRenderer->color.r);
                ItemTip(kTipMeshColor);
                ImGui::Checkbox("Checker Texture", &entity->meshRenderer->checkerTexture);
                ItemTip(kTipMeshCheckerTexture);
                if (DrawTextureSlotField("MeshTexture", "Texture",
                                         entity->meshRenderer->texturePath, kTipMeshTexture) &&
                    !entity->meshRenderer->texturePath.empty()) {
                    entity->meshRenderer->checkerTexture = false;
                }
                DragFloatField("UV Repeat", &entity->meshRenderer->uvRepeat, 0.1f, 0.1f,
                               50.0f);
                NumericItemTip(kTipMeshUvRepeat);
                // マテリアルのスカラー上書き（-1: モデル側の値を使う）。
                {
                    bool useModelMaterial =
                        entity->meshRenderer->materialRoughness < 0.0f &&
                        entity->meshRenderer->materialMetallic < 0.0f &&
                        entity->meshRenderer->materialNormalScale < 0.0f &&
                        entity->meshRenderer->materialAmbientOcclusion < 0.0f;
                    if (ImGui::Checkbox("Use Model Material", &useModelMaterial)) {
                        entity->meshRenderer->materialRoughness =
                            useModelMaterial ? -1.0f : 0.5f;
                        entity->meshRenderer->materialMetallic =
                            useModelMaterial ? -1.0f : 0.0f;
                        entity->meshRenderer->materialNormalScale =
                            useModelMaterial ? -1.0f : 1.0f;
                        entity->meshRenderer->materialAmbientOcclusion =
                            useModelMaterial ? -1.0f : 1.0f;
                    }
                    ItemTip(kTipMeshUseModelMaterial);
                    if (!useModelMaterial) {
                        SliderFloatField("Roughness", &entity->meshRenderer->materialRoughness,
                                         0.0f, 1.0f);
                        NumericItemTip(kTipMaterialRoughness);
                        SliderFloatField("Metallic", &entity->meshRenderer->materialMetallic,
                                         0.0f, 1.0f);
                        NumericItemTip(kTipMaterialMetallic);
                        SliderFloatField("Normal Scale",
                                         &entity->meshRenderer->materialNormalScale, 0.0f,
                                         4.0f);
                        NumericItemTip(kTipMaterialNormalScale);
                        SliderFloatField("Ambient Occlusion",
                                         &entity->meshRenderer->materialAmbientOcclusion,
                                         0.0f, 1.0f);
                        NumericItemTip(kTipMaterialAmbientOcclusion);
                    }
                }
                // PBRテクスチャの上書き（空ならモデル側のテクスチャを使う）。
                DrawTextureSlotField("MeshNormalTexture", "Normal Texture",
                                     entity->meshRenderer->normalTexturePath,
                                     kTipMeshNormalTexture);
                DrawTextureSlotField("MeshRoughnessTexture", "Roughness Texture",
                                     entity->meshRenderer->roughnessTexturePath,
                                     kTipMeshRoughnessTexture);
                DrawTextureSlotField("MeshMetallicTexture", "Metallic Texture",
                                     entity->meshRenderer->metallicTexturePath,
                                     kTipMeshMetallicTexture);
                DrawTextureSlotField("MeshAoTexture", "AO Texture",
                                     entity->meshRenderer->ambientOcclusionTexturePath,
                                     kTipMeshAoTexture);
                // 発光（emissive）。モデル側の発光とは別に加算され、影の中でも光る。
                // 強さを1より大きくするとブルームで光って見える。
                ColorEdit3Field("Emissive Color", &entity->meshRenderer->emissiveColor.r);
                ItemTip(kTipEmissiveColor);
                SliderFloatField("Emissive Intensity",
                                 &entity->meshRenderer->emissiveIntensity, 0.0f, 8.0f);
                NumericItemTip(kTipEmissiveIntensity);
                DrawTextureSlotField("EmissiveTexture", "Emissive Texture",
                                     entity->meshRenderer->emissiveTexturePath,
                                     kTipEmissiveTexture);
                // LOD（距離で形状を軽くする）。カスタムモデルのみ意味を持つ。
                if (entity->meshRenderer->mesh == Engine::MeshType::Custom) {
                    SliderFloatField("LOD Bias", &entity->meshRenderer->lodBias, 0.1f,
                                     4.0f);
                    NumericItemTip(kTipMeshLodBias);
                    const char* lodLabels[] = {"Auto", "LOD0", "LOD1", "LOD2"};
                    int lodChoice = entity->meshRenderer->forcedLod + 1;
                    if (ImGui::Combo("Forced LOD", &lodChoice, lodLabels, 4)) {
                        entity->meshRenderer->forcedLod = lodChoice - 1;
                    }
                    ItemTip(kTipMeshForcedLod);
                }
            }
        }
        if (removeMeshRenderer) {
            entity->meshRenderer.reset();
        }
    }

    // SpriteRenderer。
    ImGui::PushID("SpriteRenderer");
    if (entity->spriteRenderer) {
        bool removeSpriteRenderer = false;
        if (DrawInspectorSection(InspectorSection::SpriteRenderer, "Sprite Renderer", true, removeSpriteRenderer)) {
            const std::string textureLabel = entity->spriteRenderer->texturePath.empty()
                                                 ? "(Drop texture / Click to select)"
                                                 : entity->spriteRenderer->texturePath;
            if (ImGui::Button(textureLabel.c_str())) {
                const std::wstring path = ShowFileDialog(
                    m_engine->GetWindow().GetHandle(), false, DialogKind::Texture, L"");
                if (!path.empty()) {
                    const std::string relative = ImportAssetFile(path);
                    if (!relative.empty()) {
                        entity->spriteRenderer->texturePath = relative;
                    }
                }
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                    const std::string dropped(static_cast<const char*>(payload->Data),
                                              static_cast<std::size_t>(payload->DataSize - 1));
                    if (IsTexturePath(dropped)) {
                        entity->spriteRenderer->texturePath = dropped;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            ItemTip(kTipSpriteTexture);
            ImGui::SameLine();
            ImGui::TextUnformatted("Texture");
            ItemTip(kTipSpriteTexture); // ラベル側ホバーでも説明を出す
            if (!entity->spriteRenderer->texturePath.empty()) {
                ImGui::SameLine();
                if (ImGui::Button("Clear Texture")) {
                    entity->spriteRenderer->texturePath.clear();
                }
                ItemTip(kTipMeshClearTexture);
            }
            ColorEdit4Field("Color", &entity->spriteRenderer->color.r);
            ItemTip(kTipSpriteColor);
            DragFloat2Field("Size", &entity->spriteRenderer->size.x, 0.05f, 0.01f, 100.0f);
            NumericItemTip(kTipSpriteSize);
            ImGui::Checkbox("Flip X", &entity->spriteRenderer->flipX);
            ItemTip(kTipSpriteFlipX);
            ImGui::SameLine();
            ImGui::Checkbox("Flip Y", &entity->spriteRenderer->flipY);
            ItemTip(kTipSpriteFlipY);
            DragIntField("Sorting Order", &entity->spriteRenderer->sortingOrder, 1.0f, -100, 100);
            NumericItemTip(kTipSortingOrder);
        }
        if (removeSpriteRenderer) {
            entity->spriteRenderer.reset();
        }
    }
    ImGui::PopID();

    // TextRenderer。
    ImGui::PushID("TextRenderer");
    if (entity->textRenderer) {
        bool removeTextRenderer = false;
        if (DrawInspectorSection(InspectorSection::TextRenderer, "Text Renderer", true, removeTextRenderer)) {
            char textBuffer[512];
            CopyUtf8Truncated(textBuffer, sizeof(textBuffer), entity->textRenderer->text);
            if (ImGui::InputTextMultiline("Text", textBuffer, sizeof(textBuffer),
                                          ImVec2(-1.0f, 60.0f))) {
                entity->textRenderer->text = textBuffer;
            }
            ItemTip(kTipTextContent);
            const std::string fontLabel = entity->textRenderer->fontPath.empty()
                                              ? "(Default font / Click to select)"
                                              : entity->textRenderer->fontPath;
            if (ImGui::Button(fontLabel.c_str())) {
                const std::wstring path = ShowFileDialog(
                    m_engine->GetWindow().GetHandle(), false, DialogKind::Font, L"");
                if (!path.empty()) {
                    const std::string relative = ImportAssetFile(path);
                    if (!relative.empty()) {
                        entity->textRenderer->fontPath = relative;
                    }
                }
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                    const std::string dropped(static_cast<const char*>(payload->Data),
                                              static_cast<std::size_t>(payload->DataSize - 1));
                    if (IsFontPath(dropped)) {
                        entity->textRenderer->fontPath = dropped;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            ItemTip(kTipTextFont);
            ImGui::SameLine();
            ImGui::TextUnformatted("Font");
            ItemTip(kTipTextFont); // ラベル側ホバーでも説明を出す
            if (!entity->textRenderer->fontPath.empty()) {
                ImGui::SameLine();
                if (ImGui::Button("Clear Font")) {
                    entity->textRenderer->fontPath.clear();
                }
                ItemTip(kTipTextClearFont);
            }
            DragFloatField("Size", &entity->textRenderer->size, 0.02f, 0.01f, 100.0f);
            NumericItemTip(kTipTextSize);
            ColorEdit4Field("Color", &entity->textRenderer->color.r);
            ItemTip(kTipTextColor);
            const char* alignments[] = {"Left", "Center", "Right"};
            int alignmentIndex = static_cast<int>(entity->textRenderer->alignment);
            if (ImGui::Combo("Alignment", &alignmentIndex, alignments, 3)) {
                entity->textRenderer->alignment =
                    static_cast<Engine::TextAlignment>(alignmentIndex);
            }
            ItemTip(kTipTextAlignment);
            DragIntField("Sorting Order", &entity->textRenderer->sortingOrder, 1.0f, -100, 100);
            NumericItemTip(kTipSortingOrder);
        }
        if (removeTextRenderer) {
            entity->textRenderer.reset();
        }
    }
    ImGui::PopID();

    // AudioSource。
    ImGui::PushID("AudioSource");
    if (entity->audioSource) {
        bool removeAudioSource = false;
        if (DrawInspectorSection(InspectorSection::AudioSource, "Audio Source", true, removeAudioSource)) {
            const std::string clipLabel = entity->audioSource->clipPath.empty()
                                              ? "(Drop audio / Click to select)"
                                              : entity->audioSource->clipPath;
            if (ImGui::Button(clipLabel.c_str())) {
                const std::wstring path = ShowFileDialog(
                    m_engine->GetWindow().GetHandle(), false, DialogKind::Audio, L"");
                if (!path.empty()) {
                    const std::string relative = ImportAssetFile(path);
                    if (!relative.empty()) {
                        entity->audioSource->clipPath = relative;
                        if (m_playing) {
                            m_engine->GetAudio().RestartSceneSource(m_scene, entity->id);
                        }
                    }
                }
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                    const std::string dropped(static_cast<const char*>(payload->Data),
                                              static_cast<std::size_t>(payload->DataSize - 1));
                    if (IsAudioPath(dropped)) {
                        entity->audioSource->clipPath = dropped;
                        if (m_playing) {
                            m_engine->GetAudio().RestartSceneSource(m_scene, entity->id);
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }
            ItemTip(kTipAudioClip);
            ImGui::SameLine();
            ImGui::TextUnformatted("Clip");
            ItemTip(kTipAudioClip); // ラベル側ホバーでも説明を出す
            const bool volumeChanged =
                SliderFloatField("Volume", &entity->audioSource->volume, 0.0f, 1.0f);
            NumericItemTip(kTipAudioVolume);
            const bool pitchChanged =
                SliderFloatField("Pitch", &entity->audioSource->pitch, 0.0f, 2.0f);
            NumericItemTip(kTipAudioPitch);
            if (m_playing && (volumeChanged || pitchChanged)) {
                // 再生中のシーン音源へ即時反映する。
                m_engine->GetAudio().SetSceneSourceParameters(
                    entity->id, entity->audioSource->volume, entity->audioSource->pitch);
            }
            const bool loopChanged = ImGui::Checkbox("Loop", &entity->audioSource->loop);
            ItemTip(kTipAudioLoop);
            ImGui::SameLine();
            const bool playOnStartChanged =
                ImGui::Checkbox("Play On Start", &entity->audioSource->playOnStart);
            ItemTip(kTipAudioPlayOnStart);
            if (m_playing && (loopChanged || playOnStartChanged)) {
                m_engine->GetAudio().RestartSceneSource(m_scene, entity->id);
            }
            // Play中はシーン音源の再生と競合するためプレビュー操作を無効化する
            // （Stop All でシーン音源まで止めてしまうのを防ぐ）。
            ImGui::BeginDisabled(m_playing);
            if (ImGui::Button("Preview Play")) {
                m_engine->GetAudio().Play(entity->audioSource->clipPath,
                                          entity->audioSource->volume, entity->audioSource->loop,
                                          entity->audioSource->pitch);
            }
            ItemTipWithReason(m_playing, kTipAudioPreviewPlay, kTipAudioPreviewPlayReason);
            ImGui::SameLine();
            if (ImGui::Button("Stop All")) {
                m_engine->GetAudio().StopAll();
            }
            ItemTipWithReason(m_playing, kTipAudioStopAll, kTipAudioPreviewPlayReason);
            ImGui::EndDisabled();
        }
        if (removeAudioSource) {
            entity->audioSource.reset();
        }
    }
    ImGui::PopID();

    // ParticleEmitter。
    ImGui::PushID("ParticleEmitter");
    if (entity->particleEmitter) {
        bool removeParticleEmitter = false;
        if (DrawInspectorSection(InspectorSection::ParticleEmitter, "Particle Emitter", true, removeParticleEmitter)) {
            Engine::ParticleEmitterComponent& emitter = *entity->particleEmitter;
            const std::string textureLabel = emitter.texturePath.empty()
                                                 ? "(Default / Click to select)"
                                                 : emitter.texturePath;
            if (ImGui::Button(textureLabel.c_str())) {
                const std::wstring path = ShowFileDialog(
                    m_engine->GetWindow().GetHandle(), false, DialogKind::Texture, L"");
                if (!path.empty()) {
                    const std::string relative = ImportAssetFile(path);
                    if (!relative.empty()) {
                        emitter.texturePath = relative;
                    }
                }
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                    const std::string dropped(static_cast<const char*>(payload->Data),
                                              static_cast<std::size_t>(payload->DataSize - 1));
                    if (IsTexturePath(dropped)) {
                        emitter.texturePath = dropped;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            ItemTip(kTipParticleTexture);
            ImGui::SameLine();
            ImGui::TextUnformatted("Texture");
            ItemTip(kTipParticleTexture); // ラベル側ホバーでも説明を出す
            if (!emitter.texturePath.empty()) {
                ImGui::SameLine();
                if (ImGui::Button("Clear Texture")) {
                    emitter.texturePath.clear();
                }
                ItemTip(kTipMeshClearTexture);
            }
            DragIntField("Max Particles", &emitter.maxParticles, 1.0f, 1, 10000);
            NumericItemTip(kTipParticleMaxParticles);
            DragFloatField("Emission Rate", &emitter.emissionRate, 0.5f, 0.0f, 10000.0f);
            NumericItemTip(kTipParticleEmissionRate);
            DragIntField("Burst Count", &emitter.burstCount, 1.0f, 0, 10000);
            NumericItemTip(kTipParticleBurstCount);
            DragFloatField("Lifetime Min", &emitter.lifetimeMin, 0.02f, 0.01f, 100.0f);
            NumericItemTip(kTipParticleLifetimeMin);
            DragFloatField("Lifetime Max", &emitter.lifetimeMax, 0.02f, 0.01f, 100.0f);
            NumericItemTip(kTipParticleLifetimeMax);
            DragFloatField("Speed Min", &emitter.speedMin, 0.05f, 0.0f, 1000.0f);
            NumericItemTip(kTipParticleSpeedMin);
            DragFloatField("Speed Max", &emitter.speedMax, 0.05f, 0.0f, 1000.0f);
            NumericItemTip(kTipParticleSpeedMax);
            DragFloat3Field("Direction", &emitter.direction.x, 0.05f);
            NumericItemTip(kTipParticleDirection);
            SliderFloatField("Spread Angle", &emitter.spreadAngle, 0.0f, 180.0f);
            NumericItemTip(kTipParticleSpreadAngle);
            DragFloat3Field("Gravity", &emitter.gravity.x, 0.05f);
            NumericItemTip(kTipParticleGravity);
            DragFloatField("Start Size", &emitter.startSize, 0.01f, 0.0f, 100.0f);
            NumericItemTip(kTipParticleStartSize);
            DragFloatField("End Size", &emitter.endSize, 0.01f, 0.0f, 100.0f);
            NumericItemTip(kTipParticleEndSize);
            ColorEdit4Field("Start Color", &emitter.startColor.r);
            ItemTip(kTipParticleStartColor);
            ColorEdit4Field("End Color", &emitter.endColor.r);
            ItemTip(kTipParticleEndColor);
            DragFloatField("Rotation Speed", &emitter.rotationSpeed, 1.0f, -3600.0f, 3600.0f);
            NumericItemTip(kTipParticleRotationSpeed);
            ImGui::Checkbox("Loop", &emitter.loop);
            ItemTip(kTipParticleLoop);
            ImGui::SameLine();
            ImGui::Checkbox("Play On Start", &emitter.playOnStart);
            ItemTip(kTipParticlePlayOnStart);
            ImGui::SameLine();
            ImGui::Checkbox("World Space", &emitter.worldSpace);
            ItemTip(kTipParticleWorldSpace);
            const char* blendModes[] = {"Alpha", "Additive"};
            int blendIndex = static_cast<int>(emitter.blendMode);
            if (ImGui::Combo("Blend Mode", &blendIndex, blendModes, 2)) {
                emitter.blendMode = static_cast<Engine::ParticleBlendMode>(blendIndex);
            }
            ItemTip(kTipParticleBlendMode);
            DragIntField("Sorting Order", &emitter.sortingOrder, 1.0f, -100, 100);
            NumericItemTip(kTipSortingOrder);
            if (ImGui::Button("Emit Burst")) {
                m_particleSystem.Emit(m_scene, entity->id,
                                      emitter.burstCount > 0 ? emitter.burstCount : 20);
            }
            ItemTip(kTipParticleEmitBurst);
        }
        if (removeParticleEmitter) {
            entity->particleEmitter.reset();
        }
    }
    ImGui::PopID();

    // Animator。
    ImGui::PushID("Animator");
    if (entity->animator) {
        bool removeAnimator = false;
        if (DrawInspectorSection(InspectorSection::Animator, "Animator", true, removeAnimator)) {
            Engine::AnimatorComponent& animator = *entity->animator;
            ImGui::Checkbox("Idle (Breathing / Head Sway)", &animator.idleEnabled);
            ItemTip(kTipAnimatorIdle);
            ImGui::Checkbox("Blink (eye_close)", &animator.blinkEnabled);
            ItemTip(kTipAnimatorBlink);
            SliderFloatField("Speed", &animator.speed, 0.0f, 2.0f);
            NumericItemTip(kTipAnimatorSpeed);
            {
                const std::string motionLabel = animator.motionPath.empty()
                                                    ? "(Drop .fbx / Click to select)"
                                                    : animator.motionPath;
                if (ImGui::Button(motionLabel.c_str())) {
                    const std::wstring path = ShowFileDialog(
                        m_engine->GetWindow().GetHandle(), false, DialogKind::Motion, L"");
                    if (!path.empty()) {
                        const std::string relative = ImportAssetFile(path);
                        if (!relative.empty()) {
                            animator.motionPath = relative;
                            animator.clipName.clear();
                            m_animationSystem.PlayAnimation(entity->id, "");
                        }
                    }
                }
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                        const std::string dropped(static_cast<const char*>(payload->Data),
                                                  static_cast<std::size_t>(payload->DataSize - 1));
                        if (IsModelPath(dropped)) {
                            animator.motionPath = dropped;
                            animator.clipName.clear();
                            m_animationSystem.PlayAnimation(entity->id, "");
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                ItemTip(kTipAnimatorMotion);
                ImGui::SameLine();
                ImGui::TextUnformatted("Motion");
                ItemTip(kTipAnimatorMotion); // ラベル側ホバーでも説明を出す
            }
            if (!animator.motionPath.empty()) {
                const std::vector<std::string> clipNames =
                    m_animationSystem.GetMotionClipNames(animator.motionPath);
                const std::string currentClip =
                    animator.clipName.empty() && !clipNames.empty() ? clipNames[0]
                                                                    : animator.clipName;
                if (ImGui::BeginCombo("Clip", currentClip.c_str())) {
                    for (const std::string& clipName : clipNames) {
                        if (ImGui::Selectable(clipName.c_str(), clipName == currentClip)) {
                            animator.clipName = clipName;
                            m_animationSystem.PlayAnimation(entity->id, clipName);
                        }
                    }
                    ImGui::EndCombo();
                }
                ItemTip(kTipAnimatorClip);
                ImGui::Checkbox("Loop", &animator.loop);
                ItemTip(kTipAnimatorLoop);
                ImGui::Checkbox("Play On Start", &animator.playing);
                ItemTip(kTipAnimatorPlayOnStart);
                ImGui::Checkbox("Idle With Clip", &animator.idleWithClip);
                ItemTip(kTipAnimatorIdleWithClip);
                if (ImGui::Button("Play")) {
                    if (animator.HasStateMachine()) {
                        const std::string current =
                            m_animationSystem.GetCurrentStateName(entity->id);
                        m_animationSystem.PlayAnimationState(
                            entity->id,
                            current.empty() && animator.DefaultState()
                                ? animator.DefaultState()->name
                                : current);
                    } else {
                        m_animationSystem.PlayAnimation(entity->id, animator.clipName);
                    }
                }
                ItemTip(kTipAnimatorPlay);
                ImGui::SameLine();
                if (ImGui::Button("Stop")) {
                    m_animationSystem.StopAnimation(entity->id);
                }
                ItemTip(kTipAnimatorStop);
                ImGui::SameLine();
                ImGui::TextUnformatted(m_animationSystem.IsAnimationPlaying(entity->id)
                                           ? "Playing"
                                           : "Stopped");
            }
            if (!m_playing) {
                DrawAnimationPreviewControls(*entity);
            }
            {
                // ルートモーション（腰の移動）の扱い。
                static const char* kRootMotionLabels[] = {
                    "Bone Root (Default)", "In Place", "Apply To Entity"};
                int rootMotionIndex = static_cast<int>(animator.rootMotionMode);
                if (ImGui::BeginCombo("Root Motion", kRootMotionLabels[rootMotionIndex])) {
                    for (int i = 0; i < 3; ++i) {
                        if (ImGui::Selectable(kRootMotionLabels[i], i == rootMotionIndex)) {
                            animator.rootMotionMode =
                                static_cast<Engine::RootMotionMode>(i);
                        }
                    }
                    ImGui::EndCombo();
                }
                ItemTip(kTipAnimatorRootMotion);
                if (animator.rootMotionMode == Engine::RootMotionMode::InPlace) {
                    ImGui::Checkbox("Keep Vertical Motion", &animator.rootMotionKeepY);
                    ItemTip(kTipAnimatorKeepVerticalMotion);
                }
            }
            ImGui::Separator();
            ImGui::TextUnformatted("State Machine");
            if (animator.HasStateMachine()) {
                const std::string currentState =
                    m_animationSystem.GetCurrentStateName(entity->id);
                ImGui::Text("Current State: %s (%.2f)",
                            currentState.empty() ? "(none)" : currentState.c_str(),
                            m_animationSystem.GetCurrentStateNormalizedTime(entity->id));
                for (const Engine::AnimatorParameter& parameter : animator.parameters) {
                    if (parameter.type == Engine::AnimatorParameterType::Float) {
                        ImGui::Text("  %s = %.3f", parameter.name.c_str(),
                                    m_animationSystem.GetAnimatorFloat(entity->id,
                                                                       parameter.name));
                    } else if (parameter.type == Engine::AnimatorParameterType::Bool) {
                        ImGui::Text("  %s = %s", parameter.name.c_str(),
                                    m_animationSystem.GetAnimatorBool(entity->id,
                                                                      parameter.name)
                                        ? "true"
                                        : "false");
                    } else {
                        ImGui::Text("  %s = %s", parameter.name.c_str(),
                                    m_animationSystem.IsAnimatorTriggerSet(entity->id,
                                                                           parameter.name)
                                        ? "(set)"
                                        : "-");
                    }
                }
                if (ImGui::Button("Restart State Machine")) {
                    m_animationSystem.RestartStateMachine(entity->id);
                }
                ItemTip(kTipAnimatorRestartStateMachine);
            }
            // パラメータ一覧。
            ImGui::TextUnformatted("Parameters");
            // パラメータの定義（名前・型・既定値）は構造のためPlay中は変更できない。
            // Play中の値操作は下の実行時パラメータ欄から行う。
            ImGui::BeginDisabled(m_playing);
            int removeParameter = -1;
            for (std::size_t i = 0; i < animator.parameters.size(); ++i) {
                Engine::AnimatorParameter& parameter = animator.parameters[i];
                ImGui::PushID(static_cast<int>(1000 + i));
                char paramNameBuffer[128];
                CopyUtf8Truncated(paramNameBuffer, sizeof(paramNameBuffer), parameter.name);
                ImGui::SetNextItemWidth(120.0f);
                if (ImGui::InputText("##ParamName", paramNameBuffer, sizeof(paramNameBuffer))) {
                    // 改名時は遷移条件の参照と実行時の値も追随させる。
                    const std::string oldName = parameter.name;
                    parameter.name = paramNameBuffer;
                    for (Engine::AnimationTransition& transition : animator.transitions) {
                        for (Engine::TransitionCondition& condition : transition.conditions) {
                            if (condition.parameter == oldName) {
                                condition.parameter = parameter.name;
                            }
                        }
                    }
                    m_animationSystem.NotifyParameterRenamed(entity->id, oldName,
                                                             parameter.name);
                }
                StructuralItemTip(m_playing, kTipAnimatorParamName);
                ImGui::SameLine();
                const char* typeNames[] = {"Float", "Bool", "Trigger"};
                int typeIndex = static_cast<int>(parameter.type);
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::Combo("##ParamType", &typeIndex, typeNames, 3)) {
                    parameter.type = static_cast<Engine::AnimatorParameterType>(typeIndex);
                }
                StructuralItemTip(m_playing, kTipAnimatorParamType);
                ImGui::SameLine();
                if (parameter.type == Engine::AnimatorParameterType::Float) {
                    ImGui::SetNextItemWidth(80.0f);
                    DragFloatField("##ParamDefault", &parameter.defaultFloat, 0.05f);
                    StructuralNumericItemTip(m_playing, kTipAnimatorParamDefault);
                } else if (parameter.type == Engine::AnimatorParameterType::Bool) {
                    ImGui::Checkbox("##ParamDefault", &parameter.defaultBool);
                    StructuralItemTip(m_playing, kTipAnimatorParamDefault);
                }
                ImGui::SameLine();
                if (ImGui::Button("X")) {
                    removeParameter = static_cast<int>(i);
                }
                StructuralItemTip(m_playing, kTipDeleteEntry);
                ImGui::PopID();
            }
            if (removeParameter >= 0) {
                // 削除したパラメータを参照する条件も取り除く
                // （残ると未定義パラメータとして評価され続ける）。
                const std::string removedName =
                    animator.parameters[removeParameter].name;
                animator.parameters.erase(animator.parameters.begin() + removeParameter);
                for (Engine::AnimationTransition& transition : animator.transitions) {
                    auto& conditions = transition.conditions;
                    conditions.erase(
                        std::remove_if(conditions.begin(), conditions.end(),
                                       [&](const Engine::TransitionCondition& condition) {
                                           return condition.parameter == removedName;
                                       }),
                        conditions.end());
                }
            }
            if (ImGui::Button("Add Parameter")) {
                Engine::AnimatorParameter parameter;
                // 削除後に同名が重複しないよう未使用の名前を探す。
                int suffix = static_cast<int>(animator.parameters.size()) + 1;
                const auto nameTaken = [&](const std::string& candidate) {
                    for (const Engine::AnimatorParameter& existing : animator.parameters) {
                        if (existing.name == candidate) {
                            return true;
                        }
                    }
                    return false;
                };
                while (nameTaken("param" + std::to_string(suffix))) {
                    ++suffix;
                }
                parameter.name = "param" + std::to_string(suffix);
                animator.parameters.push_back(std::move(parameter));
            }
            StructuralItemTip(m_playing, kTipAnimatorAddParameter);
            ImGui::EndDisabled();
            if (m_playing && !animator.parameters.empty()) {
                // 実行時パラメータの操作欄（Play中のみ。保存されない）。
                ImGui::TextDisabled("Runtime parameters (Play only):");
                for (std::size_t i = 0; i < animator.parameters.size(); ++i) {
                    const Engine::AnimatorParameter& parameter = animator.parameters[i];
                    ImGui::PushID(static_cast<int>(7000 + i));
                    if (parameter.type == Engine::AnimatorParameterType::Float) {
                        float value = m_animationSystem.GetAnimatorFloat(entity->id,
                                                                        parameter.name);
                        if (DragFloatField(parameter.name.c_str(), &value, 0.02f)) {
                            m_animationSystem.SetAnimatorFloat(entity->id, parameter.name,
                                                               value);
                        }
                        NumericItemTip(kTipRuntimeParamFloat);
                    } else if (parameter.type == Engine::AnimatorParameterType::Bool) {
                        bool value = m_animationSystem.GetAnimatorBool(entity->id,
                                                                       parameter.name);
                        if (ImGui::Checkbox(parameter.name.c_str(), &value)) {
                            m_animationSystem.SetAnimatorBool(entity->id, parameter.name,
                                                              value);
                        }
                        ItemTip(kTipRuntimeParamBool);
                    } else {
                        if (ImGui::Button(("Set Trigger: " + parameter.name).c_str())) {
                            m_animationSystem.SetAnimatorTrigger(entity->id, parameter.name);
                        }
                        ItemTip(kTipRuntimeParamTrigger);
                        ImGui::SameLine();
                        ImGui::TextDisabled(m_animationSystem.IsAnimatorTriggerSet(
                                                entity->id, parameter.name)
                                                ? "(set)"
                                                : "");
                    }
                    ImGui::PopID();
                }
            }
            // ステート一覧。
            ImGui::TextUnformatted("States");
            int removeState = -1;
            for (std::size_t i = 0; i < animator.states.size(); ++i) {
                Engine::AnimationState& state = animator.states[i];
                ImGui::PushID(static_cast<int>(2000 + i));
                char stateNameBuffer[128];
                CopyUtf8Truncated(stateNameBuffer, sizeof(stateNameBuffer), state.name);
                // ステートの改名・削除は構造変更のためPlay中は無効化する
                // （クリップ・速度等の値は下で編集できる）。
                ImGui::BeginDisabled(m_playing);
                ImGui::SetNextItemWidth(120.0f);
                if (ImGui::InputText("##StateName", stateNameBuffer, sizeof(stateNameBuffer))) {
                    // 改名時は開始ステート・遷移の参照と実行時の現在ステートも追随させる。
                    const std::string oldName = state.name;
                    state.name = stateNameBuffer;
                    if (animator.defaultState == oldName) {
                        animator.defaultState = state.name;
                    }
                    for (Engine::AnimationTransition& transition : animator.transitions) {
                        if (transition.fromState == oldName) {
                            transition.fromState = state.name;
                        }
                        if (transition.toState == oldName) {
                            transition.toState = state.name;
                        }
                    }
                    m_animationSystem.NotifyStateRenamed(entity->id, oldName, state.name);
                }
                StructuralItemTip(m_playing, kTipAnimatorStateName);
                ImGui::SameLine();
                if (ImGui::Button("X")) {
                    removeState = static_cast<int>(i);
                }
                StructuralItemTip(m_playing, kTipDeleteEntry);
                ImGui::EndDisabled();
                const std::string stateMotionLabel =
                    state.motionPath.empty() ? "(Animator Motion)" : state.motionPath;
                if (ImGui::Button(stateMotionLabel.c_str())) {
                    const std::wstring path = ShowFileDialog(
                        m_engine->GetWindow().GetHandle(), false, DialogKind::Motion, L"");
                    if (!path.empty()) {
                        const std::string relative = ImportAssetFile(path);
                        if (!relative.empty()) {
                            state.motionPath = relative;
                            state.clipName.clear();
                        }
                    }
                }
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                        const std::string dropped(static_cast<const char*>(payload->Data),
                                                  static_cast<std::size_t>(payload->DataSize - 1));
                        if (IsModelPath(dropped)) {
                            state.motionPath = dropped;
                            state.clipName.clear();
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                ItemTip(kTipAnimatorStateMotion);
                ImGui::SameLine();
                ImGui::TextUnformatted("Motion");
                ItemTip(kTipAnimatorStateMotion); // ラベル側ホバーでも説明を出す
                const std::string effectiveMotion =
                    state.motionPath.empty() ? animator.motionPath : state.motionPath;
                if (!effectiveMotion.empty()) {
                    const std::vector<std::string> clipNames =
                        m_animationSystem.GetMotionClipNames(effectiveMotion);
                    const std::string currentClip =
                        state.clipName.empty() && !clipNames.empty() ? clipNames[0]
                                                                     : state.clipName;
                    if (ImGui::BeginCombo("Clip", currentClip.c_str())) {
                        for (const std::string& clipName : clipNames) {
                            if (ImGui::Selectable(clipName.c_str(), clipName == currentClip)) {
                                state.clipName = clipName;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ItemTip(kTipAnimatorStateClip);
                }
                SliderFloatField("State Speed", &state.speed, 0.0f, 2.0f);
                NumericItemTip(kTipAnimatorStateSpeed);
                ImGui::Checkbox("State Loop", &state.loop);
                ItemTip(kTipAnimatorStateLoop);
                {
                    // ステートごとのルートモーション上書き（既定はAnimator設定）。
                    static const char* kStateRootMotionLabels[] = {
                        "Inherit", "Bone Root", "In Place", "Apply To Entity"};
                    const int stateRootMotionIndex = state.rootMotionMode + 1;
                    if (ImGui::BeginCombo("State Root Motion",
                                          kStateRootMotionLabels[stateRootMotionIndex])) {
                        for (int i = 0; i < 4; ++i) {
                            if (ImGui::Selectable(kStateRootMotionLabels[i],
                                                  i == stateRootMotionIndex)) {
                                state.rootMotionMode = i - 1;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ItemTip(kTipAnimatorStateRootMotion);
                }
                ImGui::Separator();
                ImGui::PopID();
            }
            if (removeState >= 0) {
                // 削除したステートを参照する遷移と開始ステート指定も取り除く。
                const std::string removedName = animator.states[removeState].name;
                animator.states.erase(animator.states.begin() + removeState);
                auto& transitions = animator.transitions;
                transitions.erase(
                    std::remove_if(transitions.begin(), transitions.end(),
                                   [&](const Engine::AnimationTransition& transition) {
                                       return transition.fromState == removedName ||
                                              transition.toState == removedName;
                                   }),
                    transitions.end());
                if (animator.defaultState == removedName) {
                    animator.defaultState.clear(); // 先頭ステートが開始ステートになる
                }
            }
            ImGui::BeginDisabled(m_playing);
            if (ImGui::Button("Add State")) {
                Engine::AnimationState state;
                // 削除後に同名が重複しないよう未使用の名前を探す。
                int suffix = static_cast<int>(animator.states.size()) + 1;
                const auto nameTaken = [&](const std::string& candidate) {
                    for (const Engine::AnimationState& existing : animator.states) {
                        if (existing.name == candidate) {
                            return true;
                        }
                    }
                    return false;
                };
                while (nameTaken("State" + std::to_string(suffix))) {
                    ++suffix;
                }
                state.name = "State" + std::to_string(suffix);
                animator.states.push_back(std::move(state));
            }
            StructuralItemTip(m_playing, kTipAnimatorAddState);
            ImGui::EndDisabled();
            if (animator.HasStateMachine()) {
                const std::string defaultLabel =
                    animator.defaultState.empty() ? animator.states[0].name
                                                 : animator.defaultState;
                if (ImGui::BeginCombo("Default State", defaultLabel.c_str())) {
                    for (const Engine::AnimationState& state : animator.states) {
                        if (ImGui::Selectable(state.name.c_str(),
                                              state.name == animator.defaultState)) {
                            animator.defaultState = state.name;
                        }
                    }
                    ImGui::EndCombo();
                }
                ItemTip(kTipAnimatorDefaultState);
            }
            // 遷移一覧。
            ImGui::TextUnformatted("Transitions");
            int removeTransition = -1;
            for (std::size_t i = 0; i < animator.transitions.size(); ++i) {
                Engine::AnimationTransition& transition = animator.transitions[i];
                ImGui::PushID(static_cast<int>(3000 + i));
                const std::string fromLabel =
                    transition.fromState == "*" ? "Any State" : transition.fromState;
                // 遷移の接続先・条件の対象は構造のためPlay中は変更できない
                // （時間・しきい値などの数値は下で編集できる）。
                ImGui::BeginDisabled(m_playing);
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::BeginCombo("##From", fromLabel.c_str())) {
                    if (ImGui::Selectable("Any State", transition.fromState == "*")) {
                        transition.fromState = "*";
                    }
                    for (const Engine::AnimationState& state : animator.states) {
                        if (ImGui::Selectable(state.name.c_str(),
                                              state.name == transition.fromState)) {
                            transition.fromState = state.name;
                        }
                    }
                    ImGui::EndCombo();
                }
                StructuralItemTip(m_playing, kTipAnimatorTransitionFrom);
                ImGui::SameLine();
                ImGui::TextUnformatted("->");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::BeginCombo("##To", transition.toState.c_str())) {
                    for (const Engine::AnimationState& state : animator.states) {
                        if (ImGui::Selectable(state.name.c_str(),
                                              state.name == transition.toState)) {
                            transition.toState = state.name;
                        }
                    }
                    ImGui::EndCombo();
                }
                StructuralItemTip(m_playing, kTipAnimatorTransitionTo);
                ImGui::SameLine();
                if (ImGui::Button("X")) {
                    removeTransition = static_cast<int>(i);
                }
                StructuralItemTip(m_playing, kTipDeleteEntry);
                ImGui::EndDisabled();
                ImGui::Checkbox("Has Exit Time", &transition.hasExitTime);
                ItemTip(kTipAnimatorHasExitTime);
                if (transition.hasExitTime) {
                    SliderFloatField("Exit Time", &transition.exitTime, 0.0f, 1.0f);
                    NumericItemTip(kTipAnimatorExitTime);
                }
                SliderFloatField("Transition Duration", &transition.transitionDuration,
                                 0.0f, 5.0f);
                NumericItemTip(kTipAnimatorTransitionDuration);
                ImGui::Checkbox("Can Interrupt", &transition.canInterrupt);
                ItemTip(kTipAnimatorCanInterrupt);
                int removeCondition = -1;
                for (std::size_t c = 0; c < transition.conditions.size(); ++c) {
                    Engine::TransitionCondition& condition = transition.conditions[c];
                    ImGui::PushID(static_cast<int>(c));
                    ImGui::BeginDisabled(m_playing);
                    ImGui::SetNextItemWidth(110.0f);
                    if (ImGui::BeginCombo("##CondParam", condition.parameter.c_str())) {
                        for (const Engine::AnimatorParameter& parameter : animator.parameters) {
                            if (ImGui::Selectable(parameter.name.c_str(),
                                                  parameter.name == condition.parameter)) {
                                condition.parameter = parameter.name;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    StructuralItemTip(m_playing, kTipAnimatorCondParam);
                    ImGui::SameLine();
                    const char* kindNames[] = {"Greater", "Less", "True", "False", "Trigger"};
                    int kindIndex = static_cast<int>(condition.kind);
                    ImGui::SetNextItemWidth(90.0f);
                    if (ImGui::Combo("##CondKind", &kindIndex, kindNames, 5)) {
                        condition.kind =
                            static_cast<Engine::TransitionConditionKind>(kindIndex);
                    }
                    StructuralItemTip(m_playing, kTipAnimatorCondKind);
                    ImGui::EndDisabled();
                    if (condition.kind == Engine::TransitionConditionKind::FloatGreater ||
                        condition.kind == Engine::TransitionConditionKind::FloatLess) {
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(80.0f);
                        DragFloatField("##CondThreshold", &condition.threshold, 0.05f);
                        NumericItemTip(kTipAnimatorCondThreshold);
                    }
                    ImGui::SameLine();
                    ImGui::BeginDisabled(m_playing);
                    if (ImGui::Button("X")) {
                        removeCondition = static_cast<int>(c);
                    }
                    StructuralItemTip(m_playing, kTipDeleteEntry);
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                if (removeCondition >= 0) {
                    transition.conditions.erase(transition.conditions.begin() + removeCondition);
                }
                ImGui::BeginDisabled(m_playing);
                if (ImGui::Button("Add Condition")) {
                    Engine::TransitionCondition condition;
                    if (!animator.parameters.empty()) {
                        condition.parameter = animator.parameters[0].name;
                    }
                    transition.conditions.push_back(std::move(condition));
                }
                StructuralItemTip(m_playing, kTipAnimatorAddCondition);
                ImGui::EndDisabled();
                ImGui::Separator();
                ImGui::PopID();
            }
            if (removeTransition >= 0) {
                animator.transitions.erase(animator.transitions.begin() + removeTransition);
            }
            ImGui::BeginDisabled(m_playing);
            if (ImGui::Button("Add Transition")) {
                Engine::AnimationTransition transition;
                transition.fromState =
                    animator.states.empty() ? "*" : animator.states[0].name;
                transition.toState =
                    animator.states.size() > 1 ? animator.states[1].name
                    : animator.states.empty() ? std::string{}
                                              : animator.states[0].name;
                animator.transitions.push_back(std::move(transition));
            }
            StructuralItemTip(m_playing, kTipAnimatorAddTransition);
            ImGui::EndDisabled();
            // スプリングボーン（髪・スカート等の揺れ物理）。
            ImGui::Separator();
            ImGui::TextUnformatted("Spring Bones");
            ImGui::Checkbox("Spring Enabled", &animator.springEnabled);
            ItemTip(kTipAnimatorSpringEnabled);
            const Engine::ModelSkeleton* skeleton = m_sceneRenderer.GetModelSkeleton(*entity);
            const auto boneCombo = [&](const char* label, std::string& boneName,
                                       const char* tooltip) {
                if (skeleton && !skeleton->bones.empty()) {
                    if (ImGui::BeginCombo(label, boneName.c_str())) {
                        for (const Engine::ModelBone& bone : skeleton->bones) {
                            if (ImGui::Selectable(bone.name.c_str(), bone.name == boneName)) {
                                boneName = bone.name;
                            }
                        }
                        ImGui::EndCombo();
                    }
                } else {
                    char boneBuffer[128];
                    CopyUtf8Truncated(boneBuffer, sizeof(boneBuffer), boneName);
                    if (ImGui::InputText(label, boneBuffer, sizeof(boneBuffer))) {
                        boneName = boneBuffer;
                    }
                }
                StructuralItemTip(m_playing, tooltip);
            };
            // チェーン構成（対象ボーン・追加削除・自動検出）は構造のためPlay中は変更できない。
            ImGui::BeginDisabled(m_playing);
            if (ImGui::Button("Auto Detect Spring Bones")) {
                if (skeleton) {
                    animator.springChains = Engine::DetectSpringBoneChains(*skeleton);
                    if (animator.springColliders.empty()) {
                        // 頭と胸に球コライダを置く（モデル高さから半径を決める）。
                        float minY = 1e9f;
                        float maxY = -1e9f;
                        for (const Engine::ModelBone& bone : skeleton->bones) {
                            minY = std::min(minY, bone.bindWorld.m[3][1]);
                            maxY = std::max(maxY, bone.bindWorld.m[3][1]);
                        }
                        const float height = std::max(maxY - minY, 0.1f);
                        if (skeleton->FindBone("Head") >= 0) {
                            Engine::SpringBoneCollider collider;
                            collider.boneName = "Head";
                            collider.offset = {0.0f, height * 0.03f, 0.0f};
                            collider.radius = height * 0.10f;
                            animator.springColliders.push_back(std::move(collider));
                        }
                        if (skeleton->FindBone("Chest") >= 0) {
                            Engine::SpringBoneCollider collider;
                            collider.boneName = "Chest";
                            collider.radius = height * 0.11f;
                            animator.springColliders.push_back(std::move(collider));
                        }
                    }
                }
            }
            StructuralItemTip(m_playing, kTipAnimatorAutoDetectSpringBones);
            ImGui::EndDisabled();
            if (!skeleton) {
                ImGui::TextUnformatted("(skinned FBX model required)");
            }
            int removeChain = -1;
            for (std::size_t i = 0; i < animator.springChains.size(); ++i) {
                Engine::SpringBoneChain& chain = animator.springChains[i];
                ImGui::PushID(static_cast<int>(4000 + i));
                ImGui::Checkbox("##ChainEnabled", &chain.enabled);
                ItemTip(kTipAnimatorChainEnabled);
                ImGui::SameLine();
                ImGui::BeginDisabled(m_playing);
                ImGui::SetNextItemWidth(160.0f);
                boneCombo("##ChainRoot", chain.rootBoneName, kTipAnimatorChainRoot);
                ImGui::SameLine();
                if (ImGui::Button("X")) {
                    removeChain = static_cast<int>(i);
                }
                StructuralItemTip(m_playing, kTipDeleteEntry);
                ImGui::EndDisabled();
                SliderFloatField("Stiffness", &chain.stiffness, 0.0f, 1.0f);
                NumericItemTip(kTipAnimatorStiffness);
                SliderFloatField("Damping", &chain.damping, 0.0f, 1.0f);
                NumericItemTip(kTipAnimatorDamping);
                SliderFloatField("Gravity Scale", &chain.gravityScale, -2.0f, 2.0f);
                NumericItemTip(kTipAnimatorGravityScale);
                DragFloatField("Radius", &chain.radius, 0.005f, 0.0f, 1.0f);
                NumericItemTip(kTipAnimatorSpringRadius);
                ImGui::Separator();
                ImGui::PopID();
            }
            if (removeChain >= 0) {
                animator.springChains.erase(animator.springChains.begin() + removeChain);
            }
            ImGui::BeginDisabled(m_playing);
            if (ImGui::Button("Add Spring Chain")) {
                Engine::SpringBoneChain chain;
                if (skeleton && !skeleton->bones.empty()) {
                    chain.rootBoneName = skeleton->bones[0].name;
                }
                animator.springChains.push_back(std::move(chain));
            }
            StructuralItemTip(m_playing, kTipAnimatorAddSpringChain);
            ImGui::EndDisabled();
            ImGui::TextUnformatted("Spring Colliders");
            int removeCollider = -1;
            for (std::size_t i = 0; i < animator.springColliders.size(); ++i) {
                Engine::SpringBoneCollider& collider = animator.springColliders[i];
                ImGui::PushID(static_cast<int>(5000 + i));
                ImGui::BeginDisabled(m_playing);
                ImGui::SetNextItemWidth(160.0f);
                boneCombo("##ColliderBone", collider.boneName,
                          kTipAnimatorColliderBone);
                ImGui::SameLine();
                if (ImGui::Button("X")) {
                    removeCollider = static_cast<int>(i);
                }
                StructuralItemTip(m_playing, kTipDeleteEntry);
                ImGui::EndDisabled();
                DragFloatField("Collider Radius", &collider.radius, 0.01f, 0.0f, 5.0f);
                NumericItemTip(kTipAnimatorColliderRadius);
                DragFloat3Field("Collider Offset", &collider.offset.x, 0.01f);
                NumericItemTip(kTipAnimatorColliderOffset);
                ImGui::Separator();
                ImGui::PopID();
            }
            if (removeCollider >= 0) {
                animator.springColliders.erase(animator.springColliders.begin() + removeCollider);
            }
            ImGui::BeginDisabled(m_playing);
            if (ImGui::Button("Add Spring Collider")) {
                Engine::SpringBoneCollider collider;
                if (skeleton && skeleton->FindBone("Head") >= 0) {
                    collider.boneName = "Head";
                }
                animator.springColliders.push_back(std::move(collider));
            }
            StructuralItemTip(m_playing, kTipAnimatorAddSpringCollider);
            ImGui::EndDisabled();
            // IK（視線追従・足の接地・汎用2ボーンIK）。
            ImGui::Separator();
            ImGui::TextUnformatted("IK");
            const auto entityCombo = [&](const char* label, std::string& targetName,
                                         const char* tooltip) {
                const std::string current = targetName.empty() ? "(None)" : targetName;
                if (ImGui::BeginCombo(label, current.c_str())) {
                    if (ImGui::Selectable("(None)", targetName.empty())) {
                        targetName.clear();
                    }
                    for (const Engine::Entity& candidate : m_scene.GetEntities()) {
                        if (candidate.id == entity->id) {
                            continue;
                        }
                        // 同名エンティティでもImGuiのIDが衝突しないようIDで区別する。
                        ImGui::PushID(static_cast<int>(candidate.id));
                        if (ImGui::Selectable(candidate.name.c_str(),
                                              candidate.name == targetName)) {
                            targetName = candidate.name;
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                ItemTip(tooltip);
            };
            ImGui::Checkbox("Look At Enabled", &animator.lookAtEnabled);
            ItemTip(kTipAnimatorLookAtEnabled);
            if (animator.lookAtEnabled) {
                entityCombo("Look At Target", animator.lookAtTargetName,
                            kTipAnimatorLookAtTarget);
                SliderFloatField("Look At Weight", &animator.lookAtWeight, 0.0f, 1.0f);
                NumericItemTip(kTipAnimatorLookAtWeight);
                SliderFloatField("Chest Weight", &animator.lookAtChestWeight, 0.0f,
                                 1.0f);
                NumericItemTip(kTipAnimatorChestWeight);
                SliderFloatField("Neck Weight", &animator.lookAtNeckWeight, 0.0f, 1.0f);
                NumericItemTip(kTipAnimatorNeckWeight);
                SliderFloatField("Head Weight", &animator.lookAtHeadWeight, 0.0f, 1.0f);
                NumericItemTip(kTipAnimatorHeadWeight);
                SliderFloatField("Max Angle (deg)", &animator.lookAtMaxAngle, 0.0f,
                                 180.0f);
                NumericItemTip(kTipAnimatorMaxAngle);
                SliderFloatField("Look At Smooth Time (0=instant)",
                                 &animator.lookAtSmoothTime, 0.0f, 2.0f);
                NumericItemTip(kTipAnimatorSmoothTime);
            }
            ImGui::Checkbox("Foot IK Enabled", &animator.footIkEnabled);
            ItemTip(kTipAnimatorFootIkEnabled);
            if (animator.footIkEnabled) {
                DragFloatField("Foot Ray Length", &animator.footRayLength, 0.05f, 0.0f,
                                 100.0f);
                NumericItemTip(kTipAnimatorFootRayLength);
                DragFloatField("Foot Height Offset (0=auto)", &animator.footHeightOffset,
                                 0.005f, 0.0f, 2.0f);
                NumericItemTip(kTipAnimatorFootHeightOffset);
                ImGui::Checkbox("Pelvis Adjust", &animator.footPelvisAdjust);
                ItemTip(kTipAnimatorPelvisAdjust);
                DragFloatField("Plant Height", &animator.footPlantHeight, 0.005f, 0.0f,
                                 2.0f);
                NumericItemTip(kTipAnimatorPlantHeight);
                DragFloatField("Plant Speed", &animator.footPlantSpeed, 0.05f, 0.0f,
                                 20.0f);
                NumericItemTip(kTipAnimatorPlantSpeed);
            }
            ImGui::TextUnformatted("IK Chains");
            int removeIkChain = -1;
            for (std::size_t i = 0; i < animator.ikChains.size(); ++i) {
                Engine::IkChain& chain = animator.ikChains[i];
                ImGui::PushID(static_cast<int>(6000 + i));
                ImGui::Checkbox("##IkChainEnabled", &chain.enabled);
                ItemTip(kTipAnimatorIkChainEnabled);
                ImGui::SameLine();
                ImGui::BeginDisabled(m_playing);
                if (ImGui::Button("X")) {
                    removeIkChain = static_cast<int>(i);
                }
                StructuralItemTip(m_playing, kTipDeleteEntry);
                ImGui::SetNextItemWidth(160.0f);
                boneCombo("Root Bone", chain.rootBoneName, kTipAnimatorIkRootBone);
                ImGui::SetNextItemWidth(160.0f);
                boneCombo("Mid Bone", chain.midBoneName, kTipAnimatorIkMidBone);
                ImGui::SetNextItemWidth(160.0f);
                boneCombo("End Bone", chain.endBoneName, kTipAnimatorIkEndBone);
                ImGui::EndDisabled();
                entityCombo("Target", chain.targetName, kTipAnimatorIkTarget);
                SliderFloatField("Weight", &chain.weight, 0.0f, 1.0f);
                NumericItemTip(kTipAnimatorIkWeight);
                ImGui::Separator();
                ImGui::PopID();
            }
            if (removeIkChain >= 0) {
                animator.ikChains.erase(animator.ikChains.begin() + removeIkChain);
            }
            ImGui::BeginDisabled(m_playing);
            if (ImGui::Button("Add IK Chain")) {
                Engine::IkChain chain;
                if (skeleton) {
                    // 腕チェーンを初期値にする（無ければ先頭ボーン）。
                    const auto pickBone = [&](const char* name) {
                        return skeleton->FindBone(name) >= 0 ? std::string(name)
                                                             : std::string{};
                    };
                    chain.rootBoneName = pickBone("UpperArm.L");
                    chain.midBoneName = pickBone("LowerArm.L");
                    chain.endBoneName = pickBone("Hand.L");
                    if (chain.rootBoneName.empty() && !skeleton->bones.empty()) {
                        chain.rootBoneName = skeleton->bones[0].name;
                        chain.midBoneName = skeleton->bones[0].name;
                        chain.endBoneName = skeleton->bones[0].name;
                    }
                }
                animator.ikChains.push_back(std::move(chain));
            }
            StructuralItemTip(m_playing, kTipAnimatorAddIkChain);
            ImGui::EndDisabled();
            ImGui::TextUnformatted("Blend shapes: Entity.SetBlendShape from C#");
        }
        if (removeAnimator) {
            entity->animator.reset();
        }
    }
    ImGui::PopID();

    // Light。
    if (entity->light) {
        bool removeLight = false;
        if (DrawInspectorSection(InspectorSection::Light, "Light", true, removeLight)) {
            Engine::LightComponent& light = *entity->light;
            static const char* kLightTypeLabels[] = {"Directional", "Point", "Spot"};
            const int lightTypeIndex = static_cast<int>(light.type);
            if (ImGui::BeginCombo("Type", kLightTypeLabels[lightTypeIndex])) {
                for (int i = 0; i < 3; ++i) {
                    if (ImGui::Selectable(kLightTypeLabels[i], i == lightTypeIndex)) {
                        Engine::ApplyLightTypeChange(
                            light, static_cast<Engine::LightType>(i));
                    }
                }
                ImGui::EndCombo();
            }
            ItemTip(kTipLightType);
            ColorEdit3Field("Light Color", &light.color.r);
            ItemTip(kTipLightColor);
            SliderFloatField("Intensity", &light.intensity, 0.0f, 10.0f);
            NumericItemTip(kTipLightIntensity);
            if (light.type != Engine::LightType::Directional) {
                DragFloatField("Range", &light.range, 0.1f, 0.1f, 1000.0f);
                NumericItemTip(kTipLightRange);
                // 上限で落とされた局所ライトは理由を表示する。
                if (m_sceneRenderer.GetLightFrameStats().droppedLocalLightIds.count(
                        entity->id) > 0) {
                    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                                       "ライトの上限（256灯）を超えているため、"
                                       "このライトは描画に使われません。");
                }
            }
            if (light.type == Engine::LightType::Spot) {
                SliderFloatField("Spot Inner Angle", &light.spotInnerAngle, 0.0f, 179.0f);
                NumericItemTip(kTipLightSpotInnerAngle);
                SliderFloatField("Spot Outer Angle", &light.spotOuterAngle, 1.0f, 179.0f);
                NumericItemTip(kTipLightSpotOuterAngle);
                // 内側半角が外側半角を超えないようにする。
                light.spotInnerAngle =
                    std::min(light.spotInnerAngle, light.spotOuterAngle);
            }
            SliderFloatField("Ambient Strength", &light.ambientStrength, 0.0f, 2.0f);
            NumericItemTip(kTipLightAmbientStrength);
            ImGui::Checkbox("Cast Shadow", &light.castShadow);
            ItemTip(kTipLightCastShadow);
            if (light.castShadow) {
                SliderFloatField("Shadow Strength", &light.shadowStrength, 0.0f, 1.0f);
                NumericItemTip(kTipLightShadowStrength);
                if (light.type == Engine::LightType::Directional) {
                    DragFloatField("Shadow Distance", &light.shadowDistance, 0.5f, 1.0f,
                                     500.0f);
                    NumericItemTip(kTipLightShadowDistance);
                }
                static const int kShadowMapSizes[] = {1024, 2048, 4096};
                static const char* kShadowMapSizeLabels[] = {"1024", "2048", "4096"};
                int shadowMapSizeIndex = light.shadowMapSize <= 1024 ? 0
                                         : light.shadowMapSize <= 2048 ? 1
                                                                        : 2;
                if (ImGui::BeginCombo("Shadow Map Size",
                                      kShadowMapSizeLabels[shadowMapSizeIndex])) {
                    for (int i = 0; i < 3; ++i) {
                        if (ImGui::Selectable(kShadowMapSizeLabels[i],
                                              i == shadowMapSizeIndex)) {
                            light.shadowMapSize = kShadowMapSizes[i];
                        }
                    }
                    ImGui::EndCombo();
                }
                ItemTip(kTipLightShadowMapSize);
                // 影が描かれない場合は理由を表示する（上限超過・強さ0・作成失敗）。
                const auto& shadowStatuses =
                    m_sceneRenderer.GetLightFrameStats().shadowStatusByEntity;
                const auto statusIt = shadowStatuses.find(entity->id);
                if (statusIt != shadowStatuses.end()) {
                    const char* message =
                        Engine::ShadowStatusMessage(statusIt->second, light.type);
                    if (message[0] != '\0') {
                        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s", message);
                    }
                }
            }
        }
        if (removeLight) {
            entity->light.reset();
        }
    }

    // Camera。
    if (entity->camera) {
        bool removeCamera = false;
        if (DrawInspectorSection(InspectorSection::Camera, "Camera", true, removeCamera)) {
            ImGui::Checkbox("Orthographic (2D)", &entity->camera->orthographic);
            ItemTip(kTipCameraOrthographic);
            if (entity->camera->orthographic) {
                SliderFloatField("Ortho Size", &entity->camera->orthoHalfHeight, 0.5f, 50.0f);
                NumericItemTip(kTipCameraOrthoSize);
            } else {
                float fovDeg = entity->camera->fovY * kRadToDeg;
                if (SliderFloatField("FOV", &fovDeg, 20.0f, 120.0f)) {
                    entity->camera->fovY = fovDeg * kDegToRad;
                }
                NumericItemTip(kTipCameraFov);
            }
            bool isMain = entity->camera->isMain;
            // 最後のメインカメラのチェックは外せないようにする
            // （メインが0件のシーンを作らないため。切り替えは他のカメラ側で行う）。
            int mainCount = 0;
            for (const Engine::Entity& other : m_scene.GetEntities()) {
                if (other.camera && other.camera->isMain) {
                    ++mainCount;
                }
            }
            const bool isLastMain = isMain && mainCount <= 1;
            ImGui::BeginDisabled(isLastMain);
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
            ImGui::EndDisabled();
            if (isLastMain && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                ImGui::SetTooltip(
                    "最後のメインカメラは解除できません。先に別のカメラを\nメインに設定してください。");
            } else if (!isLastMain) {
                ItemTip(kTipCameraMain);
            }
        }
        if (removeCamera) {
            entity->camera.reset();
        }
    }

    // Rotator。
    if (entity->rotator) {
        bool removeRotator = false;
        if (DrawInspectorSection(InspectorSection::Rotator, "Rotator", true, removeRotator)) {
            DragFloat3Field("Degrees Per Second", &entity->rotator->degreesPerSecond.x, 1.0f);
            NumericItemTip(kTipRotatorDegreesPerSecond);
        }
        if (removeRotator) {
            entity->rotator.reset();
        }
    }

    // Collider。
    ImGui::PushID("Collider");
    if (entity->collider) {
        bool removeCollider = false;
        if (DrawInspectorSection(InspectorSection::Collider, "Collider", true, removeCollider)) {
            const char* shapeName =
                entity->collider->shape == Engine::ColliderShape::Sphere ? "Sphere" : "Box";
            if (ImGui::BeginCombo("Shape", shapeName)) {
                if (ImGui::Selectable("Box",
                                      entity->collider->shape == Engine::ColliderShape::Box)) {
                    entity->collider->shape = Engine::ColliderShape::Box;
                }
                if (ImGui::Selectable("Sphere",
                                      entity->collider->shape == Engine::ColliderShape::Sphere)) {
                    entity->collider->shape = Engine::ColliderShape::Sphere;
                }
                ImGui::EndCombo();
            }
            ItemTip(kTipColliderShape);
            if (entity->collider->shape == Engine::ColliderShape::Sphere) {
                DragFloatField("Radius", &entity->collider->radius, 0.02f, 0.01f, 100.0f);
                NumericItemTip(kTipColliderRadius);
            } else {
                DragFloat3Field("Size", &entity->collider->size.x, 0.05f, 0.01f, 100.0f);
                NumericItemTip(kTipColliderSize);
            }
            DragFloat3Field("Offset", &entity->collider->offset.x, 0.05f);
            NumericItemTip(kTipColliderOffset);
            ImGui::Checkbox("Is Trigger", &entity->collider->isTrigger);
            ItemTip(kTipColliderIsTrigger);
        }
        if (removeCollider) {
            entity->collider.reset();
        }
    }
    ImGui::PopID();

    // Rigidbody。
    ImGui::PushID("Rigidbody");
    if (entity->rigidbody) {
        bool removeRigidbody = false;
        if (DrawInspectorSection(InspectorSection::Rigidbody, "Rigidbody", true, removeRigidbody)) {
            DragFloat3Field("Velocity", &entity->rigidbody->velocity.x, 0.1f);
            NumericItemTip(kTipRigidbodyVelocity);
            ImGui::Checkbox("Use Gravity", &entity->rigidbody->useGravity);
            ItemTip(kTipRigidbodyUseGravity);
            SliderFloatField("Bounciness", &entity->rigidbody->bounciness, 0.0f, 1.0f);
            NumericItemTip(kTipRigidbodyBounciness);
        }
        if (removeRigidbody) {
            entity->rigidbody.reset();
        }
    }
    ImGui::PopID();

    // Script。
    ImGui::PushID("Script");
    if (entity->script) {
        bool removeScript = false;
        if (DrawInspectorSection(InspectorSection::Script, "Script", true, removeScript)) {
            const std::string scriptLabel = entity->script->scriptPath.empty()
                                                ? "(Drop .cs / Click to select)"
                                                : entity->script->scriptPath;
            // スクリプトの差し替えは構造変更のためPlay中は無効化する
            // （Play開始時にコンパイル済みで、差し替えても反映されない）。
            // ファイルを開いて読むことだけは許可する。
            ImGui::BeginDisabled(m_playing);
            if (ImGui::Button(scriptLabel.c_str())) {
                const std::wstring path = ShowFileDialog(
                    m_engine->GetWindow().GetHandle(), false, DialogKind::Script, L"");
                if (!path.empty()) {
                    const std::string relative = ImportAssetFile(path);
                    if (!relative.empty()) {
                        entity->script->scriptPath = relative;
                    }
                }
            }
            StructuralItemTip(m_playing, kTipScriptFile);
            ImGui::EndDisabled();
            if (!m_playing && ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                    const std::string dropped(static_cast<const char*>(payload->Data),
                                              static_cast<std::size_t>(payload->DataSize - 1));
                    if (IsScriptPath(dropped)) {
                        entity->script->scriptPath = dropped;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            ImGui::SameLine();
            ImGui::TextUnformatted("Script");
            StructuralItemTip(m_playing, kTipScriptFile); // ラベル側ホバーでも説明を出す
            if (!entity->script->scriptPath.empty()) {
                if (ImGui::Button("Open Script")) {
                    OpenScriptFile(entity->script->scriptPath);
                }
                ItemTip(kTipScriptOpen);
                ImGui::SameLine();
                ImGui::BeginDisabled(m_playing);
                if (ImGui::Button("Clear Script")) {
                    entity->script->scriptPath.clear();
                }
                ImGui::EndDisabled();
                StructuralItemTip(m_playing, kTipScriptClear);
            } else {
                ImGui::BeginDisabled(m_playing);
                if (ImGui::Button("Create Script")) {
                    CreateScriptForEntity(*entity);
                }
                ImGui::EndDisabled();
                StructuralItemTip(m_playing, kTipScriptCreate);
            }
        }
        if (removeScript) {
            entity->script.reset();
        }
    }
    ImGui::PopID();

    // UiElement（画面固定UI）。
    ImGui::PushID("UiElement");
    if (entity->uiElement) {
        bool removeUiElement = false;
        if (DrawInspectorSection(InspectorSection::UiElement, "UI Element", true,
                                 removeUiElement)) {
            UiInspectorCallbacks callbacks;
            callbacks.pickTexture = [this]() {
                const std::wstring path = ShowFileDialog(
                    m_engine->GetWindow().GetHandle(), false, DialogKind::Texture, L"");
                return path.empty() ? std::string{} : ImportAssetFile(path);
            };
            callbacks.pickFont = [this]() {
                const std::wstring path = ShowFileDialog(
                    m_engine->GetWindow().GetHandle(), false, DialogKind::Font, L"");
                return path.empty() ? std::string{} : ImportAssetFile(path);
            };
            callbacks.isTexturePath = [](const std::string& path) {
                return IsTexturePath(path);
            };
            callbacks.isFontPath = [](const std::string& path) { return IsFontPath(path); };
            DrawUiElementInspectorFields(*entity->uiElement, m_scene, callbacks);
            ImGui::TextDisabled("Drag the element in the viewport to move it.");
        }
        if (removeUiElement) {
            entity->uiElement.reset();
        }
    }
    ImGui::PopID();

    // コンポーネント追加は1つのボタン＋ポップアップにまとめる。
    ImGui::Separator();
    ImGui::BeginDisabled(m_playing);
    if (ImGui::Button("Add Component", ImVec2(-1.0f, 0.0f))) {
        ImGui::OpenPopup("AddComponentPopup");
    }
    ImGui::EndDisabled();
    StructuralItemTip(m_playing, kTipAddComponent);
    if (ImGui::BeginPopup("AddComponentPopup")) {
        if (!entity->meshRenderer) {
            const bool clicked = ImGui::MenuItem("Mesh Renderer");
            ItemTip(kTipSectionMeshRenderer);
            if (clicked) {
                entity->meshRenderer = Engine::MeshRendererComponent{};
            }
        }
        if (!entity->spriteRenderer) {
            const bool clicked = ImGui::MenuItem("Sprite Renderer");
            ItemTip(kTipSectionSpriteRenderer);
            if (clicked) {
                entity->spriteRenderer = Engine::SpriteRendererComponent{};
            }
        }
        if (!entity->textRenderer) {
            const bool clicked = ImGui::MenuItem("Text Renderer");
            ItemTip(kTipSectionTextRenderer);
            if (clicked) {
                entity->textRenderer = Engine::TextRendererComponent{};
            }
        }
        if (!entity->audioSource) {
            const bool clicked = ImGui::MenuItem("Audio Source");
            ItemTip(kTipSectionAudioSource);
            if (clicked) {
                entity->audioSource = Engine::AudioSourceComponent{};
            }
        }
        if (!entity->particleEmitter) {
            const bool clicked = ImGui::MenuItem("Particle Emitter");
            ItemTip(kTipSectionParticleEmitter);
            if (clicked) {
                entity->particleEmitter = Engine::ParticleEmitterComponent{};
            }
        }
        if (!entity->light) {
            const bool clicked = ImGui::MenuItem("Light");
            ItemTip(kTipSectionLight);
            if (clicked) {
                entity->light = Engine::LightComponent{};
            }
        }
        if (!entity->camera) {
            const bool clicked = ImGui::MenuItem("Camera");
            ItemTip(kTipSectionCamera);
            if (clicked) {
                entity->camera = Engine::CameraComponent{};
            }
        }
        if (!entity->rotator) {
            const bool clicked = ImGui::MenuItem("Rotator");
            ItemTip(kTipSectionRotator);
            if (clicked) {
                entity->rotator = Engine::RotatorComponent{};
            }
        }
        if (!entity->collider) {
            const bool clicked = ImGui::MenuItem("Collider");
            ItemTip(kTipSectionCollider);
            if (clicked) {
                entity->collider = Engine::ColliderComponent{};
            }
        }
        if (!entity->rigidbody) {
            const bool clicked = ImGui::MenuItem("Rigidbody");
            ItemTip(kTipSectionRigidbody);
            if (clicked) {
                entity->rigidbody = Engine::RigidbodyComponent{};
            }
        }
        if (!entity->script) {
            const bool clicked = ImGui::MenuItem("Script");
            ItemTip(kTipSectionScript);
            if (clicked) {
                entity->script = Engine::ScriptComponent{};
            }
        }
        if (!entity->animator) {
            const bool clicked = ImGui::MenuItem("Animator");
            ItemTip(kTipSectionAnimator);
            if (clicked) {
                entity->animator = Engine::AnimatorComponent{};
            }
        }
        if (!entity->uiElement) {
            const bool clicked = ImGui::MenuItem("UI Image");
            ItemTip(kTipSectionUiElement);
            if (clicked) {
                entity->uiElement = Engine::MakeDefaultUiImage();
            }
        }
        if (!entity->uiElement) {
            const bool clicked = ImGui::MenuItem("UI Text");
            ItemTip(kTipSectionUiElement);
            if (clicked) {
                entity->uiElement = Engine::MakeDefaultUiText();
            }
        }
        if (!entity->uiElement) {
            const bool clicked = ImGui::MenuItem("UI Button");
            ItemTip(kTipSectionUiElement);
            if (clicked) {
                entity->uiElement = Engine::MakeDefaultUiButton();
            }
        }
        const bool allAdded = entity->meshRenderer && entity->spriteRenderer &&
                              entity->textRenderer && entity->audioSource &&
                              entity->particleEmitter && entity->light && entity->camera &&
                              entity->rotator && entity->collider && entity->rigidbody &&
                              entity->script && entity->animator && entity->uiElement;
        if (allAdded) {
            ImGui::MenuItem("(All components added)", nullptr, false, false);
        }
        ImGui::EndPopup();
    }

    ImGui::End();
    // プレハブ操作は描画後に実行する（描画中のエンティティ差し替えを避けるため）。
    ExecutePendingPrefabAction();
}

void EditorScene::RefreshSceneStats() {
    const auto meshResolver = [this](const Engine::Entity& entity,
                                     Engine::MeshStatsInfo& out) {
        return m_sceneRenderer.GetMeshStatsInfo(entity, out);
    };
    const auto textureResolver = [this](const std::string& path,
                                        SceneStatsTextureKind kind,
                                        Engine::MeshTextureStatsRef& out) {
        if (kind == SceneStatsTextureKind::Sky) {
            return m_sceneRenderer.GetSkyTextureStatsInfo(path, out);
        }
        return m_sceneRenderer.GetTextureStatsInfo(
            path,
            kind == SceneStatsTextureKind::Model ? Engine::TextureUsage::Color
                                                 : Engine::TextureUsage::Sprite,
            out);
    };
    const auto fontResolver = [this](const std::string& fontPath,
                                     Engine::MeshTextureStatsRef& out) {
        return m_sceneRenderer.GetFontStatsInfo(fontPath, out);
    };
    m_sceneStats = ComputeSceneStats(m_scene, meshResolver, textureResolver, 8, fontResolver);
    m_sceneStatsValid = true;
}

void EditorScene::DrawSceneStatsPanel() {
    if (!m_showSceneStats) {
        return;
    }
    if (!ImGui::Begin("Scene Stats", &m_showSceneStats)) {
        ImGui::End();
        return;
    }
    // 統計に影響する内容が変わったときだけ再計算する（毎フレーム全走査しない）。
    // テクスチャの非同期読み込みが完了すると実寸法が分かるようになるため、
    // 読み込み世代番号も指紋に混ぜる。
    const std::uint64_t fingerprint =
        SceneStatsFingerprint(m_scene) ^
        (m_sceneRenderer.GetTextureLoadGeneration() * 0x9E3779B97F4A7C15ull) ^
        (m_sceneRenderer.GetMaterialGeneration() * 0xC2B2AE3D27D4EB4Full);
    if (!m_sceneStatsValid || fingerprint != m_sceneStatsFingerprint) {
        m_sceneStatsFingerprint = fingerprint;
        RefreshSceneStats();
    }

    SceneStatsRuntimeInfo runtime;
    runtime.playing = m_playing;
    runtime.paused = m_paused;
    runtime.fps = m_frameStats.Fps();
    runtime.frameAverageMs = m_frameStats.AverageMs();
    runtime.frameMaxMs = m_frameStats.MaxMs();
    const Engine::SceneRenderer::DrawCallStats drawCalls = m_sceneRenderer.GetDrawCallStats();
    runtime.drawCallsTotal = drawCalls.total;
    runtime.drawCallsShadow = drawCalls.shadow;
    runtime.drawCallsOutline = drawCalls.outline;
    const Engine::SceneRenderer::LightFrameStats& lightStats =
        m_sceneRenderer.GetLightFrameStats();
    runtime.lightCount = lightStats.totalLights;
    runtime.localLightCount = lightStats.localLights;
    runtime.droppedLightCount =
        lightStats.droppedLocalLights + lightStats.droppedDirectionalLights;
    runtime.clusterMaxLights = lightStats.maxLightsPerCluster;
    runtime.clusterAssignments = lightStats.clusterAssignments;
    runtime.shadowLightCount = lightStats.directionalShadowCount +
                               lightStats.spotShadowCount + lightStats.pointShadowCount;
    runtime.aliveParticles = m_particleSystem.GetTotalParticleCount();

    const SceneStatsPanelResult result =
        DrawSceneStatsPanelContent(m_sceneStats, runtime, PrimarySelectedId());
    if (result.clickedEntityId != 0 && m_scene.FindEntity(result.clickedEntityId)) {
        SetSingleSelection(result.clickedEntityId);
        m_selectionAnchorId = result.clickedEntityId;
    }
    ImGui::End();
}

std::string EditorScene::ReferenceCurrentScenePath() const {
    // Play中は遷移先シーンがメモリ上の現在のシーンになる。
    if (m_playing) {
        return m_playScenePath;
    }
    return CurrentSceneRelativePath();
}

void EditorScene::DrawAssetReferencesPanel() {
    if (!m_showAssetReferences) {
        return;
    }
    if (m_assetRefFocusRequested) {
        // 右クリックメニューから開いた場合はタブを前面に出す。
        ImGui::SetNextWindowFocus();
        m_assetRefFocusRequested = false;
    }
    if (!ImGui::Begin("Asset References", &m_showAssetReferences)) {
        ImGui::End();
        return;
    }
    // 走査は必要時に行い、結果をキャッシュする（指紋が変わったときだけ走査し直す）。
    const std::string fingerprint = ComputeAssetReferenceFingerprint();
    if (!m_assetRefCacheValid || fingerprint != m_assetRefFingerprint) {
        m_assetRefFingerprint = fingerprint;
        RefreshAssetReferenceIndex();
    }

    AssetReferencesPanelData data;
    data.targetPath = m_selectedAssetPath;
    data.targetKindLabel = AssetKindName(ClassifyAssetPath(m_selectedAssetPath));
    const std::string currentRelative = ReferenceCurrentScenePath();
    data.currentSceneLabel =
        currentRelative.empty() ? "(unsaved scene)" : currentRelative;
    data.failedFiles = m_assetRefIndex.failedFiles;
    data.playing = m_playing;
    if (!data.targetPath.empty()) {
        // 現在のシーン分は未保存の変更も反映されるよう、毎回メモリから集める。
        data.hits = CurrentSceneReferenceHits(m_scene, currentRelative, data.targetPath);
        std::vector<AssetReferenceHit> fileHits =
            FindAssetReferences(m_assetRefIndex, data.targetPath);
        data.hits.insert(data.hits.end(), fileHits.begin(), fileHits.end());
    }

    const AssetReferencesPanelResult result = DrawAssetReferencesPanelContent(data);
    if (result.refreshClicked) {
        m_assetRefCacheValid = false;
    }
    if (result.clickedHitIndex >= 0 &&
        static_cast<std::size_t>(result.clickedHitIndex) < data.hits.size()) {
        JumpToAssetReference(data.hits[static_cast<std::size_t>(result.clickedHitIndex)]);
    }
    ImGui::End();
}

void EditorScene::DrawUndoHistoryPanel() {
    if (!m_showUndoHistory) {
        return;
    }
    if (!ImGui::Begin("Undo History", &m_showUndoHistory)) {
        ImGui::End();
        return;
    }
    const std::vector<std::string> undoLabels = m_undoHistory.UndoLabels();
    const std::vector<std::string> redoLabels = m_undoHistory.RedoLabels();
    const UndoHistoryPanelResult result = DrawUndoHistoryPanelContent(
        undoLabels, redoLabels, m_undoHistory.DroppedOldest(), m_playing);
    if (result.clickedRow >= 0) {
        const int currentRow = static_cast<int>(undoLabels.size());
        JumpUndoHistory(result.clickedRow - currentRow);
    }
    ImGui::End();
}

void EditorScene::DrawHelpWindow() {
    if (!m_showHelp) {
        return;
    }
    ImGui::SetNextWindowSize({640.0f, 560.0f}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Help", &m_showHelp)) {
        ImGui::End();
        return;
    }
    const HelpWindowResult result = DrawHelpWindowContent(m_shortcuts, m_helpWindowState);
    if (result.openShortcutsRequested) {
        m_showShortcuts = true;
    }
    ImGui::End();
}

void EditorScene::RefreshAssetReferenceIndex() {
    namespace fs = std::filesystem;
    const fs::path baseDir(GetProjectDirectory());
    const std::string currentRelative = ReferenceCurrentScenePath();

    // 走査対象の列挙は指紋計算と共通化する（範囲の食い違いで
    // 外部編集を見逃さないため）。列挙は例外を投げない。
    const auto toRelative = [&baseDir](const fs::path& fullPath, std::string& outRelative) {
        return TryMakeProjectRelativePath(fullPath, baseDir, outRelative);
    };
    const std::vector<AssetReferenceFileEntry> entries = EnumerateAssetReferenceFiles(
        baseDir, !m_projectPath.empty(), toRelative);

    std::vector<AssetReferenceFileInput> inputs;
    // Deserialize したシーンは走査が終わるまで保持する（入力はポインタで参照する）。
    // 要素のアドレスが再配置で変わらないよう deque に保持する。
    std::deque<Engine::Scene> parsedScenes;
    std::deque<Engine::Scene> parsedPrefabs;
    std::deque<Engine::MaterialData> parsedMaterials;
    // 巨大なファイルで走査がメモリを使い切らないよう上限を設ける
    // （超えたファイルは読めなかったものとして扱う）。
    constexpr std::uintmax_t kMaxScanFileSize = 64ull * 1024 * 1024;
    for (const AssetReferenceFileEntry& entry : entries) {
        // 現在開いているシーンのファイルは除く（メモリ上の内容で置き換える）。
        if (!entry.isPrefab && !currentRelative.empty() &&
            IsSameAssetReferencePath(entry.relativePath, currentRelative)) {
            continue;
        }
        AssetReferenceFileInput input;
        input.relativePath = entry.relativePath;
        input.isPrefab = entry.isPrefab;
        input.isMaterial = entry.isMaterial;
        std::error_code sizeError;
        const std::uintmax_t fileSize = fs::file_size(entry.fullPath, sizeError);
        std::string text;
        if (entry.isMaterial) {
            Engine::MaterialData parsedMaterial;
            if (!sizeError && fileSize <= kMaxScanFileSize &&
                ReadTextFile(entry.fullPath.wstring(), text) &&
                Engine::ParseMaterialJson(text, parsedMaterial)) {
                parsedMaterials.push_back(parsedMaterial);
                input.material = &parsedMaterials.back();
            }
            inputs.push_back(std::move(input));
            continue;
        }
        Engine::Scene parsed;
        if (!sizeError && fileSize <= kMaxScanFileSize &&
            ReadTextFile(entry.fullPath.wstring(), text) && parsed.Deserialize(text)) {
            std::deque<Engine::Scene>& storage =
                entry.isPrefab ? parsedPrefabs : parsedScenes;
            storage.push_back(std::move(parsed));
            input.scene = &storage.back();
        }
        inputs.push_back(std::move(input));
    }

    const std::string startScene = m_projectPath.empty() ? std::string{}
                                                         : m_projectSettings.startScene;
    m_assetRefIndex = BuildAssetReferenceIndex(inputs, startScene);
    m_assetRefCacheValid = true;
    Core::LogInfo("Editor: asset references scanned");
}

std::string EditorScene::ComputeAssetReferenceFingerprint() const {
    namespace fs = std::filesystem;
    const fs::path baseDir(GetProjectDirectory());
    const auto toRelative = [&baseDir](const fs::path& fullPath, std::string& outRelative) {
        return TryMakeProjectRelativePath(fullPath, baseDir, outRelative);
    };
    const std::vector<AssetReferenceFileEntry> entries = EnumerateAssetReferenceFiles(
        baseDir, !m_projectPath.empty(), toRelative);
    const std::string startScene = m_projectPath.empty() ? std::string{}
                                                         : m_projectSettings.startScene;
    return BuildAssetReferenceFingerprint(entries, startScene, ReferenceCurrentScenePath());
}

void EditorScene::JumpToAssetReference(const AssetReferenceHit& hit) {
    if (hit.sourceIsMaterial) {
        // マテリアル由来の参照はProjectパネルでそのマテリアルを選択する。
        m_selectedAssetPath = hit.sourceFile;
        m_assetGridFolder = AssetParentPath(hit.sourceFile);
        return;
    }
    if (hit.sourceIsProjectSettings) {
        m_projectSettingsRequested = true;
        return;
    }
    if (hit.isCurrentScene) {
        if (m_scene.FindEntity(hit.record.entityId)) {
            SetSingleSelection(hit.record.entityId);
            m_selectionAnchorId = hit.record.entityId;
        }
        return;
    }
    if (hit.sourceIsPrefab || m_playing) {
        return; // プレハブファイル内は開くシーンが無く、Play中はシーンを切り替えない
    }
    // 他シーンの参照は、シーンを開いた後に選択する（未保存確認は通常フローに従う）。
    namespace fs = std::filesystem;
    const fs::path fullPath = fs::path(GetProjectDirectory()) /
                              fs::path(std::u8string(hit.sourceFile.begin(),
                                                     hit.sourceFile.end()));
    m_pendingRefSelect = true;
    m_pendingRefScenePath = fullPath.wstring();
    m_pendingRefEntityId = hit.record.entityId;
    m_pendingRefEntityName = hit.record.entityName;
    RequestAction(PendingAction::OpenSceneFile, m_pendingRefScenePath);
}

void EditorScene::ApplyPendingReferenceSelection(const std::wstring& openedPath) {
    if (!m_pendingRefSelect || openedPath != m_pendingRefScenePath) {
        m_pendingRefSelect = false;
        return;
    }
    m_pendingRefSelect = false;
    // IDで引き、無ければ名前で引く（開き直しでIDが振り直された場合の保険）。
    // エンティティ無し参照（スカイボックス等、ID 0）は名前で引かない
    // （同名の無関係なエンティティを選んでしまうため）。
    std::uint32_t entityId = m_pendingRefEntityId;
    if (entityId != 0 && !m_scene.FindEntity(entityId)) {
        const Engine::Entity* byName = m_scene.FindEntityByName(m_pendingRefEntityName);
        entityId = byName ? byName->id : 0;
    }
    if (entityId != 0) {
        SetSingleSelection(entityId);
        m_selectionAnchorId = entityId;
    }
}

void EditorScene::OpenLogSource(const Core::LogEntry& entry) {
    namespace fs = std::filesystem;
    if (!entry.HasSource()) {
        return;
    }
    // ログ追加でエントリ参照が無効化されても安全なよう、先に値を写す。
    const std::string sourcePath = entry.sourcePath;
    const int sourceLine = entry.sourceLine;
    const int sourceColumn = entry.sourceColumn;
    const std::string projectDir = fs::path(GetProjectDirectory()).string();
    const std::vector<std::string> candidates =
        ConsoleSourcePathCandidates(sourcePath, projectDir, projectDir);
    fs::path resolved;
    for (const std::string& candidate : candidates) {
        std::error_code error;
        const fs::path path(std::u8string(candidate.begin(), candidate.end()));
        if (fs::is_regular_file(path, error)) {
            resolved = path;
            break;
        }
    }
    if (resolved.empty()) {
        Core::LogError("Console: source file not found: " + sourcePath);
        return;
    }

    // VS Code があれば行ジャンプ付きで開く。code.cmd 経由（cmd.exe の引用符
    // 解釈に依存する）はやめ、Code.exe を直接起動する。code.cmd の場所から
    // 親フォルダの Code.exe を探す。
    fs::path codeExe;
    wchar_t codeCmdPath[MAX_PATH] = {};
    if (SearchPathW(nullptr, L"code.cmd", nullptr, MAX_PATH, codeCmdPath, nullptr) > 0) {
        const fs::path candidate = fs::path(codeCmdPath).parent_path().parent_path() / L"Code.exe";
        std::error_code error;
        if (fs::is_regular_file(candidate, error)) {
            codeExe = candidate;
        }
    }
    if (codeExe.empty()) {
        wchar_t directPath[MAX_PATH] = {};
        if (SearchPathW(nullptr, L"Code.exe", nullptr, MAX_PATH, directPath, nullptr) > 0) {
            codeExe = fs::path(directPath);
        }
    }
    if (!codeExe.empty()) {
        std::wstring gotoArg = resolved.wstring();
        if (sourceLine > 0) {
            gotoArg += L":" + std::to_wstring(sourceLine);
            if (sourceColumn > 0) {
                gotoArg += L":" + std::to_wstring(sourceColumn);
            }
        }
        // Windowsのパスには引用符を含められないため、単純な引用で安全に渡せる。
        std::wstring commandLine =
            L"\"" + codeExe.wstring() + L"\" -g \"" + gotoArg + L"\"";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (CreateProcessW(codeExe.wstring().c_str(), commandLine.data(), nullptr, nullptr,
                           FALSE, 0, nullptr, nullptr, &startup, &process)) {
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            return;
        }
        Core::LogWarning("Console: failed to launch VS Code; opening with the default editor.");
    }

    // 従来方式（関連付け、失敗時はメモ帳）で開く。
    const auto result = reinterpret_cast<std::intptr_t>(
        ShellExecuteW(nullptr, L"open", resolved.wstring().c_str(), nullptr, nullptr,
                      SW_SHOWNORMAL));
    if (result <= 32) {
        // メモ帳へ渡すパスは空白で割れないよう引用符で囲む。
        const std::wstring quotedPath = L"\"" + resolved.wstring() + L"\"";
        const auto fallback = reinterpret_cast<std::intptr_t>(ShellExecuteW(
            nullptr, L"open", L"notepad.exe", quotedPath.c_str(), nullptr, SW_SHOWNORMAL));
        if (fallback <= 32) {
            Core::LogError("Console: could not open source file: " + sourcePath);
        }
    }
}

void EditorScene::DrawConsolePanel() {
    ImGui::Begin("Console");
    ImGui::Text("FPS %.0f  %.1f ms", m_engine->GetFps(), m_engine->GetFrameTimeMs());

    // ワーカースレッドからのログ追加で参照が無効化されないようコピーを使う。
    const std::vector<Core::LogEntry> entries = Core::SnapshotLogEntries();
    const ConsoleLevelCounts counts = CountConsoleLevels(entries);

    // フィルタ行: レベル切替（件数付き）・検索・折りたたみ・自動スクロール・クリア。
    ImGui::Checkbox("Info", &m_consoleFilter.showInfo);
    ItemTip(kTipConsoleFilterInfo);
    ImGui::SameLine();
    ImGui::TextDisabled("(%d)", counts.info);
    ImGui::SameLine();
    ImGui::Checkbox("Warning", &m_consoleFilter.showWarning);
    ItemTip(kTipConsoleFilterWarning);
    ImGui::SameLine();
    ImGui::TextDisabled("(%d)", counts.warning);
    ImGui::SameLine();
    ImGui::Checkbox("Error", &m_consoleFilter.showError);
    ItemTip(kTipConsoleFilterError);
    ImGui::SameLine();
    ImGui::TextDisabled("(%d)", counts.error);
    ImGui::SameLine();
    ImGui::Checkbox("Collapse", &m_consoleFilter.collapseDuplicates);
    ItemTip(kTipConsoleCollapse);
    ImGui::SameLine();
    if (ImGui::Checkbox("Auto Scroll", &m_consoleAutoScroll) && m_consoleAutoScroll) {
        m_consoleScrollFollowing = true; // 明示的に有効化したら追従を再開する
    }
    ItemTip(kTipConsoleAutoScroll);
    ImGui::SameLine();
    if (ImGui::Button("Clear")) {
        Core::ClearLogEntries();
        m_consoleSelectedSequence = 0;
    }
    ItemTip(kTipConsoleClear);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint("##ConsoleSearch", "Search log...", m_consoleSearchBuffer,
                                 sizeof(m_consoleSearchBuffer))) {
        m_consoleFilter.search = m_consoleSearchBuffer;
    }
    ItemTip(kTipConsoleSearch);
    ImGui::Separator();

    const std::vector<ConsoleRow> rows = BuildConsoleRows(entries, m_consoleFilter);
    const std::uint64_t latestSequence = entries.empty() ? 0 : entries.back().sequence;
    const bool hasNewEntries = latestSequence != m_consoleLastSequence;
    m_consoleLastSequence = latestSequence;

    // 選択中エントリは通し番号から引き直す（上限破棄で消えていれば詳細を出さない）。
    const Core::LogEntry* selectedEntry =
        FindConsoleEntry(entries, m_consoleSelectedSequence);
    const float detailHeight = selectedEntry ? 92.0f : 0.0f;

    ImGui::BeginChild("LogScroll", ImVec2(0.0f, -detailHeight));
    // 追従は「明示的に外した」状態（チェック）と「スクロールで止めた」状態を
    // 分けて管理する。上へスクロールしたら追従だけ止め、末尾へ戻したら再開する。
    const bool atBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;
    if (!atBottom && !hasNewEntries) {
        m_consoleScrollFollowing = false;
    }
    if (atBottom) {
        m_consoleScrollFollowing = true;
    }
    const bool followScroll = m_consoleAutoScroll && m_consoleScrollFollowing;

    for (const ConsoleRow& row : rows) {
        // 行は通し番号のみ保持しているため、描画時にエントリを解決する。
        const Core::LogEntry* resolved = FindConsoleEntry(entries, row.sequence);
        if (!resolved) {
            continue;
        }
        const Core::LogEntry& entry = *resolved;
        ImVec4 color(0.85f, 0.85f, 0.85f, 1.0f);
        if (entry.level == Core::LogLevel::Warning) {
            color = ImVec4(1.0f, 0.85f, 0.35f, 1.0f);
        } else if (entry.level == Core::LogLevel::Error) {
            color = ImVec4(1.0f, 0.45f, 0.4f, 1.0f);
        }
        std::string label = entry.message;
        const std::string sourceLabel = ConsoleSourceLabel(entry);
        if (!sourceLabel.empty()) {
            label += "  (" + sourceLabel + ")";
        }
        if (row.count > 1) {
            label += "  x" + std::to_string(row.count);
        }
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::PushID(static_cast<int>(entry.sequence & 0x7fffffff));
        const bool selected = entry.sequence == m_consoleSelectedSequence;
        if (ImGui::Selectable(label.c_str(), selected)) {
            m_consoleSelectedSequence = entry.sequence;
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
            entry.HasSource()) {
            // 描画中に開くとログ追加で表示中の参照が無効化されるため、
            // 要求だけ記録して描画ループ終了後に実行する。
            m_consolePendingOpenSequence = entry.sequence;
        }
        ImGui::PopID();
        ImGui::PopStyleColor();
    }
    if (followScroll && hasNewEntries) {
        ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();

    // 選択中エントリの詳細（本文全文・発生源・コピー・開く）。
    // 描画直前に通し番号から引き直し、古い参照を使わない。
    selectedEntry = FindConsoleEntry(entries, m_consoleSelectedSequence);
    if (selectedEntry) {
        ImGui::Separator();
        ImGui::BeginChild("LogDetail", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
        ImGui::TextWrapped("%s", selectedEntry->message.c_str());
        if (selectedEntry->HasSource()) {
            ImGui::TextDisabled("%s", selectedEntry->sourcePath.c_str());
        }
        if (ImGui::Button("Copy")) {
            ImGui::SetClipboardText(selectedEntry->message.c_str());
        }
        ItemTip(kTipConsoleCopy);
        if (selectedEntry->HasSource()) {
            ImGui::SameLine();
            if (ImGui::Button("Open")) {
                m_consolePendingOpenSequence = selectedEntry->sequence;
            }
            ItemTip(kTipConsoleOpenSource);
        }
        ImGui::EndChild();
    }
    ImGui::End();

    // 発生源を開く処理は描画ループ終了後に実行する（ログ追加が表示中の
    // 参照を無効化しないように）。通し番号から改めて解決する。
    if (m_consolePendingOpenSequence != 0) {
        const std::uint64_t openSequence = m_consolePendingOpenSequence;
        m_consolePendingOpenSequence = 0;
        const std::vector<Core::LogEntry> latestEntries = Core::SnapshotLogEntries();
        if (const Core::LogEntry* openEntry = FindConsoleEntry(latestEntries, openSequence)) {
            OpenLogSource(*openEntry);
        }
    }
}

bool EditorScene::IsSceneDirty() const {
    return !m_playing && m_scene.Serialize() != m_savedJson;
}

void EditorScene::RequestAction(PendingAction action, const std::wstring& scenePath) {
    m_pendingAction = action;
    // OpenProjectFile では scenePath 引数にプロジェクトのパスが入る。
    if (action == PendingAction::OpenProjectFile) {
        m_pendingProjectPath = scenePath;
        m_pendingScenePath.clear();
    } else {
        m_pendingScenePath = scenePath;
        m_pendingProjectPath.clear();
    }
    if (IsSceneDirty()) {
        m_unsavedPopupRequested = true;
    } else {
        ExecutePendingAction();
    }
}

void EditorScene::ExecutePendingAction() {
    const PendingAction action = m_pendingAction;
    const std::wstring scenePath = m_pendingScenePath;
    const std::wstring projectPath = m_pendingProjectPath;
    m_pendingAction = PendingAction::None;
    m_pendingScenePath.clear();
    m_pendingProjectPath.clear();
    if (action != PendingAction::OpenSceneFile) {
        // シーンを開く以外の操作では参照ジャンプの保留を持ち越さない。
        m_pendingRefSelect = false;
    }
    switch (action) {
    case PendingAction::NewScene:
        NewScene();
        break;
    case PendingAction::NewProject:
        NewProject();
        break;
    case PendingAction::OpenProject:
        OpenProject();
        break;
    case PendingAction::OpenProjectFile:
        OpenProjectFile(projectPath);
        break;
    case PendingAction::OpenSceneDialog:
        OpenScene();
        break;
    case PendingAction::OpenSceneFile:
        OpenSceneFile(scenePath);
        break;
    case PendingAction::None:
        break;
    }
}

void EditorScene::DrawUnsavedChangesPopup() {
    if (m_unsavedPopupRequested) {
        ImGui::OpenPopup("UnsavedChanges");
        m_unsavedPopupRequested = false;
    }
    if (ImGui::BeginPopupModal("UnsavedChanges", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("The current scene has unsaved changes.");
        ImGui::TextUnformatted("Save them before continuing?");
        ImGui::Separator();
        if (ImGui::Button("Save", {100.0f, 0.0f})) {
            SaveScene(false);
            if (!IsSceneDirty()) {
                ExecutePendingAction();
                ImGui::CloseCurrentPopup();
            }
        }
        ItemTip(kTipUnsavedSave);
        ImGui::SameLine();
        if (ImGui::Button("Discard", {100.0f, 0.0f})) {
            // 破棄したシーンの復旧ファイルは残さない。
            DeleteCurrentSceneAutosave();
            ExecutePendingAction();
            ImGui::CloseCurrentPopup();
        }
        ItemTip(kTipUnsavedDiscard);
        ImGui::SameLine();
        if (ImGui::Button("Cancel", {100.0f, 0.0f})) {
            m_pendingAction = PendingAction::None;
            m_pendingScenePath.clear();
            m_pendingProjectPath.clear();
            // 取り消された場合は参照ジャンプの保留も捨てる。
            m_pendingRefSelect = false;
            ImGui::CloseCurrentPopup();
        }
        ItemTip(kTipUnsavedCancel);
        ImGui::EndPopup();
    }
}

void EditorScene::DrawProjectSettingsPopup() {
    namespace fs = std::filesystem;
    if (m_projectSettingsRequested) {
        ImGui::OpenPopup("ProjectSettings");
        m_projectSettingsRequested = false;
    }
    if (ImGui::BeginPopupModal("ProjectSettings", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        char nameBuffer[128];
        CopyUtf8Truncated(nameBuffer, sizeof(nameBuffer), m_settingsName);
        if (ImGui::InputText("Project Name", nameBuffer, sizeof(nameBuffer))) {
            m_settingsName = nameBuffer;
        }
        ItemTip(kTipSettingsProjectName);
        DragIntField("Window Width", &m_settingsWidth, 1.0f, 320, 7680);
        NumericItemTip(kTipSettingsWindowWidth);
        DragIntField("Window Height", &m_settingsHeight, 1.0f, 320, 7680);
        NumericItemTip(kTipSettingsWindowHeight);
        m_settingsWidth = std::clamp(m_settingsWidth, 320, 7680);
        m_settingsHeight = std::clamp(m_settingsHeight, 320, 7680);

        // アンチエイリアス（MSAA）の倍率。非対応環境では自動で下がる。
        const int msaaValues[] = {1, 2, 4, 8};
        const char* msaaLabels[] = {"Off", "2x", "4x", "8x"};
        int msaaIndex = 2;
        for (int i = 0; i < 4; ++i) {
            if (msaaValues[i] == m_settingsMsaaSamples) {
                msaaIndex = i;
            }
        }
        if (ImGui::Combo("Anti-Aliasing (MSAA)", &msaaIndex, msaaLabels, 4)) {
            m_settingsMsaaSamples = msaaValues[msaaIndex];
        }
        ItemTip(kTipSettingsMsaa);
        ImGui::Text("Effective: %dx", m_engine->GetGraphics().GetMsaaSamples());

        // 開始シーンは scenes/ 配下の一覧から選ぶ。
        if (ImGui::BeginCombo("Start Scene", m_settingsStartScene.c_str())) {
            std::error_code error;
            const fs::path scenesDir = fs::path(GetProjectDirectory()) / L"scenes";
            for (const fs::directory_entry& entry : fs::directory_iterator(scenesDir, error)) {
                // .prefab.json はプレハブであり開始シーン候補には出さない。
                if (!entry.is_regular_file() ||
                    ClassifyAssetPath(WideToUtf8(entry.path().filename().generic_wstring())) !=
                        AssetKind::Scene) {
                    continue;
                }
                const std::string relative = WideToUtf8(
                    fs::relative(entry.path(), fs::path(GetProjectDirectory()))
                        .generic_wstring());
                if (ImGui::Selectable(relative.c_str(), relative == m_settingsStartScene)) {
                    m_settingsStartScene = relative;
                }
            }
            ImGui::EndCombo();
        }
        ItemTip(kTipSettingsStartScene);

        // シーンの自動保存（復旧ファイルは .mudx/autosave/ 配下）。
        ImGui::Separator();
        ImGui::Checkbox("Autosave", &m_settingsAutosaveEnabled);
        ItemTip(kTipSettingsAutosave);
        ImGui::BeginDisabled(!m_settingsAutosaveEnabled);
        DragIntField("Autosave Interval (minutes)", &m_settingsAutosaveIntervalMinutes,
                     1.0f, 1, 60);
        if (m_settingsAutosaveEnabled) {
            NumericItemTip(kTipSettingsAutosaveInterval);
        } else if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::SetTooltip("%s", kTipSettingsAutosaveIntervalReason);
        }
        ImGui::EndDisabled();
        m_settingsAutosaveIntervalMinutes =
            std::clamp(m_settingsAutosaveIntervalMinutes, 1, 60);
        ImGui::Separator();
        if (ImGui::Button("Save", {100.0f, 0.0f})) {
            // 候補設定を別に作り、保存に成功したときだけメモリ上の設定へ
            // 反映する（失敗時にファイルとメモリ上の設定が食い違わないように）。
            Engine::ProjectSettings candidate = m_projectSettings;
            candidate.name = m_settingsName.empty() ? "MyGame" : m_settingsName;
            candidate.windowWidth = m_settingsWidth;
            candidate.windowHeight = m_settingsHeight;
            candidate.msaaSamples = Graphics::NormalizeMsaaSamples(m_settingsMsaaSamples);
            candidate.startScene = m_settingsStartScene;
            candidate.autosaveEnabled = m_settingsAutosaveEnabled;
            candidate.autosaveIntervalMinutes = m_settingsAutosaveIntervalMinutes;
            if (Engine::SaveProjectSettings(fs::path(m_projectPath), candidate)) {
                m_projectSettings = candidate;
                // 開始シーン参照が変わるため、参照先表示の走査キャッシュを作り直す。
                m_assetRefCacheValid = false;
                // プロジェクト名が変わった場合に備え、最近使った一覧の表示名も合わせる。
                const int recentIndex =
                    FindRecentItemIndex(m_recentItems.projects, WideToUtf8(m_projectPath));
                if (recentIndex >= 0 &&
                    m_recentItems.projects[static_cast<std::size_t>(recentIndex)].name !=
                        candidate.name) {
                    m_recentItems.projects[static_cast<std::size_t>(recentIndex)].name =
                        candidate.name;
                    SaveEditorSettings();
                }
                Core::LogInfo("Editor: project settings saved");
                // MSAA倍率を即座に反映する（Viewportは次の描画で作り直される）。
                m_engine->GetGraphics().SetMsaaSamples(m_projectSettings.msaaSamples);
            } else {
                ShowResult("Save Failed", "Could not write project.json.");
            }
            ImGui::CloseCurrentPopup();
        }
        ItemTip(kTipSettingsSave);
        ImGui::SameLine();
        if (ImGui::Button("Cancel", {100.0f, 0.0f})) {
            ImGui::CloseCurrentPopup();
        }
        ItemTip(kTipSettingsCancel);
        ImGui::EndPopup();
    }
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
    const bool dirty = IsSceneDirty();
    std::string title = "MuDX Editor - ";
    if (!m_projectPath.empty()) {
        title += m_projectSettings.name + " / ";
    }
    title += m_scene.name;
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

void EditorScene::DrawScenePanel() {
    if (!m_showSceneView) {
        m_sceneViewVisible = false;
        m_viewportHovered = false;
        m_viewportFocused = false;
        return;
    }
    // 旧レイアウト（Sceneパネルなし）から移行した場合も中央にドッキングする。
    if (ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(m_dockspaceId)) {
        ImGui::SetNextWindowDockID(central->ID, ImGuiCond_FirstUseEver);
    }
    const bool visible = ImGui::Begin("Scene", &m_showSceneView);
    m_sceneViewVisible = visible;
    if (!visible) {
        // タブの裏や折りたたみ時は描画を省略する（入力判定用の矩形も無効化する）。
        m_viewportHovered = false;
        m_viewportFocused = false;
        ImGui::End();
        return;
    }

    ImGui::BeginDisabled(m_playing);
    if (ImGui::Checkbox("2D", &m_viewport2D)) {
        CancelViewTransition(); // 表示モードの手動切り替えと補間を競合させない
    }
    ItemTipWithReason(m_playing, kTipSceneView2D, kTipSceneView2DPlayReason);
    ImGui::SameLine();
    // カメラブックマーク（保存・呼び出し・名前変更・削除）。Play中は無効。
    if (ImGui::Button("Views")) {
        ImGui::OpenPopup("CameraBookmarksPopup");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        if (m_playing) {
            ImGui::SetTooltip("カメラブックマークは編集モードで使えます。");
        } else {
            const std::string saveFirst = m_shortcuts.ShortcutLabel("bookmark_save_1");
            const std::string saveLast = m_shortcuts.ShortcutLabel("bookmark_save_9");
            const std::string recallFirst = m_shortcuts.ShortcutLabel("bookmark_recall_1");
            const std::string recallLast = m_shortcuts.ShortcutLabel("bookmark_recall_9");
            if (!saveFirst.empty() && !saveLast.empty() && !recallFirst.empty() &&
                !recallLast.empty()) {
                ImGui::SetTooltip("このシーンのカメラブックマークを開きます。\n"
                                  "%s〜%s: スロットへ保存、%s〜%s: スロットを呼び出し",
                                  saveFirst.c_str(), saveLast.c_str(), recallFirst.c_str(),
                                  recallLast.c_str());
            } else {
                ImGui::SetTooltip("このシーンのカメラブックマークを開きます。");
            }
        }
    }
    ImGui::SameLine();
    // 透視/平行投影の切り替え（3D表示のみ。2D表示中は無効）。
    ImGui::BeginDisabled(m_viewport2D);
    if (ImGui::Button(m_editorOrtho ? "Ortho" : "Persp")) {
        ToggleEditorProjection();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        if (m_viewport2D) {
            ImGui::SetTooltip("%s", kTipView2dReason);
        } else {
            const std::string projectionShortcut =
                m_shortcuts.ShortcutLabel("view_toggle_projection");
            ImGui::SetTooltip("透視投影と平行投影を切り替えます%s%s。\n"
                              "軸方向ビュー（右上の軸ギズモ・Viewメニュー・テンキー）は平行投影です。",
                              projectionShortcut.empty() ? "" : " (",
                              projectionShortcut.empty()
                                  ? ""
                                  : (projectionShortcut + ")").c_str());
        }
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (m_playing) {
        ImGui::TextDisabled("Playing: Scene view (editor camera; game input is in the Game panel)");
    } else if (m_viewport2D) {
        ImGui::TextDisabled("2D view");
    } else {
        std::string viewLabel = "3D view";
        if (m_currentAxisView != AxisView::None) {
            viewLabel += " (";
            viewLabel += AxisViewName(m_currentAxisView);
            viewLabel += m_editorOrtho ? ", Ortho)" : ", Persp)";
        } else if (m_editorOrtho) {
            viewLabel += " (Ortho)";
        }
        ImGui::TextDisabled("%s", viewLabel.c_str());
    }
    if (!m_playing) {
        const CameraBookmarkPopupResult bookmarkResult = DrawCameraBookmarksPopup(
            CurrentSceneBookmarks(), CaptureEditorView(), m_bookmarkUiState);
        if (bookmarkResult.changed) {
            SaveCameraBookmarks();
        }
        if (bookmarkResult.recallRequested) {
            GoToEditorView(bookmarkResult.recallView);
        }
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 imagePos = ImGui::GetCursorScreenPos();
    m_viewportPosX = imagePos.x;
    m_viewportPosY = imagePos.y;
    m_viewportWidth = avail.x;
    m_viewportHeight = avail.y;
    m_viewportHovered = ImGui::IsWindowHovered();
    m_viewportFocused = ImGui::IsWindowFocused();

    if (m_viewportTarget.shaderResourceView && avail.x > 0.0f && avail.y > 0.0f) {
        ImGui::Image(reinterpret_cast<ImTextureID>(m_viewportTarget.shaderResourceView.Get()),
                     avail);
        // プレハブをSceneビューへドロップすると、ドロップ位置へ配置する。
        if (!m_playing && ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
                const std::string dropped(static_cast<const char*>(payload->Data),
                                          static_cast<std::size_t>(payload->DataSize - 1));
                if (IsPrefabPath(dropped)) {
                    // ピッキングと同じレイでドロップ位置を求める
                    // （コライダへのヒット優先、無ければ y=0 平面）。
                    const ImVec2 mousePos = ImGui::GetMousePos();
                    float ndcX = 0.0f;
                    float ndcY = 0.0f;
                    ViewportNdcFromPoint(mousePos.x, mousePos.y,
                                         {imagePos.x, imagePos.y, avail.x, avail.y}, ndcX,
                                         ndcY);
                    const float aspect = avail.x / avail.y;
                    Core::Vec3 origin;
                    Core::Vec3 rayDir;
                    if (m_viewport2D) {
                        const float halfWidth = m_orthoHalfHeight * aspect;
                        origin = {m_camera2DCenter.x + ndcX * halfWidth,
                                  m_camera2DCenter.y + ndcY * m_orthoHalfHeight, 0.0f};
                        rayDir = {0.0f, 0.0f, 1.0f};
                    } else {
                        // ピッキングと同じ逆ビュー投影でレイを作る
                        // （透視・平行のどちらでも正しい原点と方向になる）。
                        Core::Mat4 view;
                        Core::Mat4 projection;
                        bool orthographic = false;
                        GetViewportViewProjection(aspect, view, projection, orthographic);
                        const Core::Mat4 inverseViewProjection =
                            Core::Mat4Inverse(Core::Mat4Multiply(view, projection));
                        const Core::Vec3 nearPoint =
                            UnprojectNdc(inverseViewProjection, ndcX, ndcY, 0.0f);
                        const Core::Vec3 farPoint =
                            UnprojectNdc(inverseViewProjection, ndcX, ndcY, 1.0f);
                        origin = nearPoint;
                        rayDir = (farPoint - nearPoint).Normalized();
                    }
                    // 平面と交わらない上向きレイ等ではカメラ位置に置かず、
                    // 注視点深度の点に置く（ComputeViewportDropPosition）。
                    // 平行投影ではレイ原点がカメラの後方にあるため、
                    // 原点から注視点深度までの距離を渡す。
                    const Core::Vec3 pivotPoint =
                        m_viewport2D ? origin
                                     : m_editorCamera.GetPosition() +
                                           m_editorCamera.GetForward() * m_viewDistance;
                    const float fallbackDistance =
                        std::max(Core::Vec3Dot(pivotPoint - origin, rayDir), 0.0f);
                    Engine::RaycastHit hit;
                    const bool raycastHit = m_scene.Raycast(origin, rayDir, 1e9f, 0, hit);
                    const DropPosition computed = ComputeViewportDropPosition(
                        {origin.x, origin.y, origin.z}, {rayDir.x, rayDir.y, rayDir.z},
                        raycastHit, {hit.point.x, hit.point.y, hit.point.z}, m_viewport2D,
                        fallbackDistance);
                    const Core::Vec3 dropPosition{computed.x, computed.y, computed.z};
                    InstantiatePrefabAsset(dropped, 0, &dropPosition);
                }
            }
            ImGui::EndDragDropTarget();
        }
    } else {
        ImGui::TextDisabled("Scene view is not available.");
    }

    // ギズモはScene画像の上に描く（このウィンドウのドローリストを使う）。
    DrawGizmo();

    // 軸ギズモ（右上のX/Y/Z向き表示）。クリックで軸方向ビューへ切り替え、
    // 中心クリックで透視/平行を切り替える。Play中・2D表示中は出さない。
    m_axisGizmoVisible = false;
    if (!m_playing && !m_viewport2D && avail.x > 120.0f && avail.y > 120.0f) {
        constexpr float kGizmoRadius = 30.0f;
        constexpr float kGizmoHalfSize = 46.0f;
        const ImVec2 gizmoCenter{imagePos.x + avail.x - kGizmoHalfSize - 6.0f,
                                 imagePos.y + kGizmoHalfSize + 6.0f};
        ImGui::SetCursorScreenPos({gizmoCenter.x - kGizmoHalfSize, gizmoCenter.y - kGizmoHalfSize});
        ImGui::InvisibleButton("##AxisGizmo", {kGizmoHalfSize * 2.0f, kGizmoHalfSize * 2.0f});
        const bool gizmoHovered = ImGui::IsItemHovered();
        const bool gizmoClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        m_axisGizmoVisible = true;
        m_axisGizmoMinX = gizmoCenter.x - kGizmoHalfSize;
        m_axisGizmoMinY = gizmoCenter.y - kGizmoHalfSize;
        m_axisGizmoMaxX = gizmoCenter.x + kGizmoHalfSize;
        m_axisGizmoMaxY = gizmoCenter.y + kGizmoHalfSize;
        const AxisGizmoResult gizmoResult = DrawAxisGizmo(
            ImGui::GetWindowDrawList(), gizmoCenter, kGizmoRadius, m_editorCamera.GetRight(),
            m_editorCamera.GetUpVector(), m_editorCamera.GetForward(), m_currentAxisView,
            m_editorOrtho, gizmoHovered, gizmoClicked);
        if (gizmoResult.viewClicked) {
            GoToAxisView(gizmoResult.view);
        } else if (gizmoResult.toggleProjection) {
            ToggleEditorProjection();
        }
        if (gizmoHovered) {
            if (gizmoResult.hoveredCenter) {
                ImGui::SetTooltip("透視投影と平行投影を切り替えます。");
            } else if (gizmoResult.hoveredView != AxisView::None) {
                ImGui::SetTooltip("%sビュー（平行投影）", AxisViewName(gizmoResult.hoveredView));
            } else {
                ImGui::SetTooltip("軸方向ビュー: 軸の端をクリックするとその方向から見ます。\n"
                                  "中心のクリックで透視投影と平行投影を切り替えます。");
            }
        }
    }

    // 操作案内を画像下部に重ねる（キー表記は現在の割り当てに追随させる）。
    std::string help;
    if (m_playing) {
        help = "Playing: Left-click = Select, Gizmo = Move, Right-hold + WASD = Fly. "
               "Game input goes to the Game panel.";
    } else {
        const std::string frameShortcut = m_shortcuts.ShortcutLabel("frame_selected");
        const std::string gizmoShortcuts = m_shortcuts.ShortcutLabel("gizmo_move") + "/" +
                                           m_shortcuts.ShortcutLabel("gizmo_rotate") + "/" +
                                           m_shortcuts.ShortcutLabel("gizmo_scale");
        help = m_viewport2D ? "Scene 2D: Left-click = Select, Ctrl+click = Multi-select"
                            : "Scene: Left-click = Select, Ctrl+click = Multi-select";
        if (!frameShortcut.empty()) {
            help += ", " + frameShortcut + " = Frame Selected";
        }
        if (gizmoShortcuts != "//") {
            help += ", " + gizmoShortcuts + " = Gizmo";
        }
        help += m_viewport2D ? ", Drag = Pan, Wheel = Zoom"
                             : ", Right-hold + WASD = Fly (Shift = Fast), Middle-drag = Pan, "
                               "Wheel = Dolly";
        help += ", Views = Camera Bookmarks";
        if (!m_viewport2D) {
            help += ", Axis Gizmo (top-right) = Axis Views";
        }
    }
    ImGui::GetWindowDrawList()->AddText(
        {imagePos.x + 10.0f, imagePos.y + avail.y - 22.0f}, IM_COL32(200, 210, 225, 200),
        help.c_str());

    ImGui::End();
}

void EditorScene::DrawGamePanel() {
    if (!m_showGameView) {
        m_gameViewVisible = false;
        m_gameHovered = false;
        m_gameFocused = false;
        return;
    }
    // 旧レイアウトから移行した場合も中央にドッキングする（Sceneとタブで並ぶ）。
    if (ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(m_dockspaceId)) {
        ImGui::SetNextWindowDockID(central->ID, ImGuiCond_FirstUseEver);
    }
    if (m_gameFocusRequested) {
        // Play開始時に前面化する（タブの裏にあっても表示されるように）。
        ImGui::SetNextWindowFocus();
        m_gameFocusRequested = false;
    }
    const bool visible = ImGui::Begin("Game", &m_showGameView);
    m_gameViewVisible = visible;
    if (!visible) {
        // タブの裏や折りたたみ時は描画を省略する（入力判定用の矩形も無効化する）。
        m_gameHovered = false;
        m_gameFocused = false;
        ImGui::End();
        return;
    }

    // アスペクト比の選択（固定比率ではレターボックス表示になる）。
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::BeginCombo("##GameAspect", GameAspectModeName(m_gameAspectMode))) {
        const GameAspectMode modes[] = {GameAspectMode::Free, GameAspectMode::Ratio16x9,
                                        GameAspectMode::Ratio16x10, GameAspectMode::Ratio4x3,
                                        GameAspectMode::Ratio1x1};
        for (const GameAspectMode mode : modes) {
            const bool selected = mode == m_gameAspectMode;
            if (ImGui::Selectable(GameAspectModeName(mode), selected)) {
                m_gameAspectMode = mode;
            }
            if (selected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    ItemTip(kTipGameAspect);
    ImGui::SameLine();
    const Engine::Entity* mainCamera = m_scene.FindMainCamera();
    if (m_playing) {
        ImGui::TextColored({0.4f, 1.0f, 0.5f, 1.0f}, "Playing");
    } else {
        ImGui::TextDisabled("Preview");
    }
    ImGui::SameLine();
    if (mainCamera) {
        ImGui::TextDisabled("Main Camera: %s", mainCamera->name.c_str());
    } else {
        ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f}, "No main camera");
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 availPos = ImGui::GetCursorScreenPos();
    const ViewportRect imageRect = ComputeGameImageRect(availPos.x, availPos.y, avail.x,
                                                        avail.y, m_gameAspectMode);
    m_gamePosX = imageRect.x;
    m_gamePosY = imageRect.y;
    m_gameWidth = imageRect.width;
    m_gameHeight = imageRect.height;
    m_gameHovered = ImGui::IsWindowHovered();
    m_gameFocused = ImGui::IsWindowFocused();

    if (!mainCamera) {
        // メインカメラが無い場合は映像の代わりに案内を出す。
        const char* message = "No main camera in this scene.\n"
                              "Add a Camera component and enable \"Main Camera\".";
        const ImVec2 textSize = ImGui::CalcTextSize(message);
        ImGui::SetCursorScreenPos(
            {availPos.x + (avail.x - textSize.x) * 0.5f,
             availPos.y + (avail.y - textSize.y) * 0.5f});
        ImGui::TextDisabled("%s", message);
    } else if (m_gameTarget.shaderResourceView && imageRect.width > 0.0f &&
               imageRect.height > 0.0f) {
        // レターボックスの余白は黒で塗る。
        ImGui::GetWindowDrawList()->AddRectFilled(
            availPos, {availPos.x + avail.x, availPos.y + avail.y}, IM_COL32(0, 0, 0, 255));
        ImGui::SetCursorScreenPos({imageRect.x, imageRect.y});
        ImGui::Image(reinterpret_cast<ImTextureID>(m_gameTarget.shaderResourceView.Get()),
                     {imageRect.width, imageRect.height});
    } else {
        ImGui::TextDisabled("Game view is not available.");
    }

    // 操作案内を画像下部に重ねる。
    const char* help = m_playing ? "Game input is active while this panel is hovered/focused."
                                 : "Preview from the main camera. Press Play to run the game.";
    if (imageRect.width > 0.0f && imageRect.height > 0.0f) {
        ImGui::GetWindowDrawList()->AddText(
            {imageRect.x + 10.0f, imageRect.y + imageRect.height - 22.0f},
            IM_COL32(200, 210, 225, 200), help);
    }

    ImGui::End();
}

void EditorScene::Render() {
    if (!m_initialized) {
        return;
    }

    // シーンはScene/Game両パネルのレンダーターゲットへ描き、画像として表示する。
    // 非表示のパネル（タブの裏・閉じている）は描画を省略する。
    // ドローコール計測はGameビュー分だけ数える（ゲーム描画の実コストを示すため。
    // Gameが描かれないフレームではSceneビュー分を数えて表示を止めない）。
    EnsureViewportRenderTarget();
    EnsureGameRenderTarget();
    Graphics::GraphicsDevice& graphics = m_engine->GetGraphics();
    const bool hasMainCamera = m_scene.FindMainCamera() != nullptr;
    const bool renderGame = m_gameViewVisible && hasMainCamera &&
                            m_gameTarget.renderTargetView != nullptr;
    const bool renderScene = m_sceneViewVisible && m_viewportTarget.renderTargetView != nullptr;
    // 両ビューの背景色（ポストプロセス有効時のHDR背景にも使う）。
    const Core::Color viewportClearColor{0.05f, 0.06f, 0.10f, 1.0f};
    if (renderScene) {
        const float aspect = static_cast<float>(m_viewportTarget.width) /
                             static_cast<float>(m_viewportTarget.height);
        graphics.BindRenderTarget(m_viewportTarget);
        graphics.ClearRenderTarget(m_viewportTarget, viewportClearColor);
        // SceneビューはPlay中もエディタカメラで描き、選択輪郭とグリッドを出す。
        // 画面固定UIは編集プレビューとして通常色で描く（ボタン判定はGame側）。
        m_sceneRenderer.Render(m_scene, GetEditorView(), GetEditorProjection(aspect),
                               m_selectedIds, true, m_viewport2D, &m_particleSystem,
                               &m_animationSystem, nullptr, !renderGame, viewportClearColor);
        // MSAA描画結果を表示用テクスチャへ解決してからパネルに表示する。
        graphics.ResolveRenderTarget(m_viewportTarget);
        graphics.BindBackBuffer();
    }
    if (renderGame) {
        const float aspect = static_cast<float>(m_gameTarget.width) /
                             static_cast<float>(m_gameTarget.height);
        Core::Mat4 view;
        Core::Mat4 projection;
        if (GetGameViewProjection(aspect, view, projection)) {
            graphics.BindRenderTarget(m_gameTarget);
            graphics.ClearRenderTarget(m_gameTarget, viewportClearColor);
            // Gameビューはゲーム映像のみ（選択輪郭・グリッドなし）。
            // Play中は画面固定UIのボタン状態も反映する。
            m_sceneRenderer.Render(m_scene, view, projection, {}, false, false,
                                   &m_particleSystem, &m_animationSystem,
                                   m_playing ? &m_screenUi : nullptr, true, viewportClearColor);
            graphics.ResolveRenderTarget(m_gameTarget);
            graphics.BindBackBuffer();
        }
    }

    // ImGuiフレームは FrameUpdate で開始済み。ここでは描画だけを行う。

    m_dockspaceId = ImGui::GetID("MuDXEditorDockSpace");
    ImGui::DockSpaceOverViewport(m_dockspaceId, ImGui::GetMainViewport());
    if (!m_dockLayoutBuilt) {
        ImGuiDockNode* node = ImGui::DockBuilderGetNode(m_dockspaceId);
        if (node && node->ChildNodes[0] == nullptr && node->Windows.empty()) {
            BuildDefaultDockLayout(m_dockspaceId);
        }
        m_dockLayoutBuilt = true;
    }

    DrawMenuBar();
    // Play中も値編集は有効（Stopで破棄される）。構造変更は各パネルで個別に無効化する。
    DrawHierarchyPanel();
    DrawInspectorPanel();
    DrawProjectPanel();
    DrawScenePanel();
    DrawGamePanel();
    DrawConsolePanel();
    DrawSceneStatsPanel();
    DrawAssetReferencesPanel();
    DrawUndoHistoryPanel();
    DrawHelpWindow();
    if (m_showShortcuts &&
        DrawShortcutsWindow(m_shortcuts, m_shortcutWindowState, m_showShortcuts)) {
        SaveShortcuts();
    }
    DrawAssetOperationPopups();
    DrawResultPopup();
    DrawUnsavedChangesPopup();
    DrawProjectSettingsPopup();
    DrawRecoveryPopup();

    CommitUndoIfChanged();
    UpdateWindowTitle();

    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    if (m_multiViewportEnabled) {
        // プラットフォームウィンドウの描画はメインのPresent後に行う
        // （ImGuiの推奨順序）。実際の描画は AfterPresent で行う。
        m_platformWindowsPending = true;
    }
}

void EditorScene::AfterPresent() {
    if (!m_initialized || !m_multiViewportEnabled || !m_platformWindowsPending) {
        return;
    }
    m_platformWindowsPending = false;
    ImGui::UpdatePlatformWindows();
    ImGui::RenderPlatformWindowsDefault();
    // プラットフォームウィンドウ側の描画でレンダーターゲットが切り替わるが、
    // メイン側は次フレームのBeginFrameでバックバッファを取り直すため問題ない。
}

} // namespace MuDX::Editor
