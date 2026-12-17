#pragma once

#include <filesystem>
#include <string>

namespace MuDX::Engine {

// プロジェクト設定（project.json）。
// プロジェクトフォルダは project.json + scenes/ + assets/ で構成される。
// アセットとシーンの相対パスはプロジェクトフォルダを基準に解決する。
struct ProjectSettings {
    std::string name = "MyGame";
    std::string startScene = "scenes/main.json"; // プロジェクトフォルダ基準の相対パス
    int windowWidth = 1280;
    int windowHeight = 720;
    int msaaSamples = 4; // MSAA倍率（1: 無効 / 2 / 4 / 8）
    bool autosaveEnabled = true;    // シーンの自動保存（エディタ用）
    int autosaveIntervalMinutes = 2; // 自動保存の間隔（分、1〜60）
};

// project.json の内容をパースする。欠けた項目は既定値で補う。壊れている場合は false。
bool ParseProjectSettings(const std::string& jsonText, ProjectSettings& outSettings);
// project.json 用のJSON文字列を作る。
std::string SerializeProjectSettings(const ProjectSettings& settings);
// ファイルから読み込む。
bool LoadProjectSettings(const std::filesystem::path& projectFile, ProjectSettings& outSettings);
// ファイルへ書き込む。
bool SaveProjectSettings(const std::filesystem::path& projectFile,
                         const ProjectSettings& settings);

} // namespace MuDX::Engine
