#include "Project.h"

#include <algorithm>
#include <cmath>
#include <fstream>

#include "../Core/Log.h"
#include "../Graphics/MsaaSettings.h"
#include "nlohmann/json.hpp"

namespace MuDX::Engine {

namespace {

using Json = nlohmann::json;

int ClampWindowSize(int value, int fallback) {
    if (value < 320 || value > 7680) {
        return fallback;
    }
    return value;
}

// 型違いの値では既定値へ落とす（手書きJSONで全体が失敗しないようにする）。
// 他の整数項目用に残す（msaaSamples は下の専用解析を使う）。
[[maybe_unused]] int IntFromJson(const Json& root, const char* key, int fallback) {
    const auto it = root.find(key);
    if (it == root.end() || !it->is_number_integer()) {
        return fallback;
    }
    return it->get<int>();
}

// msaaSamples 専用の解析。整数・符号なし・浮動小数のいずれの数値でも
// double として読み、[1, 8] へクランプして最も近い整数へ丸める。
// 8.0 や 3000000000 のような値でも意図どおりの倍率になるようにする
// （整数として読むと浮動小数は既定値へ落ち、大きな値は桁あふれする）。
// 数値でない場合は既定値へ落とす。
int MsaaSamplesFromJson(const Json& root, int fallback) {
    const auto it = root.find("msaaSamples");
    if (it == root.end() || !it->is_number()) {
        return fallback;
    }
    const double value = it->get<double>();
    if (!std::isfinite(value)) {
        return fallback;
    }
    return static_cast<int>(std::lround(std::clamp(value, 1.0, 8.0)));
}

} // namespace

bool ParseProjectSettings(const std::string& jsonText, ProjectSettings& outSettings) {
    try {
        const Json root = Json::parse(jsonText);
        if (!root.is_object()) {
            return false;
        }
        ProjectSettings settings;
        settings.name = root.value("name", settings.name);
        settings.startScene = root.value("startScene", settings.startScene);
        settings.windowWidth =
            ClampWindowSize(root.value("windowWidth", settings.windowWidth), 1280);
        settings.windowHeight =
            ClampWindowSize(root.value("windowHeight", settings.windowHeight), 720);
        settings.msaaSamples = Graphics::NormalizeMsaaSamples(
            MsaaSamplesFromJson(root, settings.msaaSamples));
        const auto autosaveIt = root.find("autosaveEnabled");
        if (autosaveIt != root.end() && autosaveIt->is_boolean()) {
            settings.autosaveEnabled = autosaveIt->get<bool>();
        }
        const auto intervalIt = root.find("autosaveIntervalMinutes");
        if (intervalIt != root.end() && intervalIt->is_number()) {
            const double value = intervalIt->get<double>();
            if (std::isfinite(value)) {
                settings.autosaveIntervalMinutes =
                    static_cast<int>(std::lround(std::clamp(value, 1.0, 60.0)));
            }
        }
        if (settings.name.empty()) {
            settings.name = "MyGame";
        }
        if (settings.startScene.empty()) {
            settings.startScene = "scenes/main.json";
        }
        outSettings = settings;
        return true;
    } catch (const std::exception&) {
        Core::LogError("Project settings parse failed: invalid JSON");
        return false;
    }
}

std::string SerializeProjectSettings(const ProjectSettings& settings) {
    Json root;
    root["version"] = 1;
    root["name"] = settings.name;
    root["startScene"] = settings.startScene;
    root["windowWidth"] = settings.windowWidth;
    root["windowHeight"] = settings.windowHeight;
    root["msaaSamples"] = Graphics::NormalizeMsaaSamples(settings.msaaSamples);
    root["autosaveEnabled"] = settings.autosaveEnabled;
    root["autosaveIntervalMinutes"] =
        std::clamp(settings.autosaveIntervalMinutes, 1, 60);
    return root.dump(2, ' ', false, Json::error_handler_t::replace);
}

bool LoadProjectSettings(const std::filesystem::path& projectFile,
                         ProjectSettings& outSettings) {
    std::ifstream stream(projectFile, std::ios::binary);
    if (!stream) {
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(stream)),
                           std::istreambuf_iterator<char>());
    return ParseProjectSettings(text, outSettings);
}

bool SaveProjectSettings(const std::filesystem::path& projectFile,
                         const ProjectSettings& settings) {
    std::error_code error;
    if (projectFile.has_parent_path()) {
        std::filesystem::create_directories(projectFile.parent_path(), error);
    }
    std::ofstream stream(projectFile, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return false;
    }
    stream << SerializeProjectSettings(settings);
    return stream.good();
}

} // namespace MuDX::Engine
