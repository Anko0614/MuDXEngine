#include "Project.h"

#include <algorithm>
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
int IntFromJson(const Json& root, const char* key, int fallback) {
    const auto it = root.find(key);
    if (it == root.end() || !it->is_number_integer()) {
        return fallback;
    }
    return it->get<int>();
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
            IntFromJson(root, "msaaSamples", settings.msaaSamples));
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
