#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "EditorTooltips.h"
#include "imgui.h"
#include "nlohmann/json.hpp"

#include "../Engine/Project.h"
#include "AssetReferences.h"
#include "AssetTree.h"
#include "Autosave.h"

namespace MuDX::Editor {

// Projectパネルのアセット操作（名前変更・移動・削除・フォルダ作成）。
//
// 名前変更と移動では、参照しているシーンJSON・プレハブJSON・
// project.json（開始シーン）と自動保存ファイル内のパスを新しいパスへ
// 書き換える。フォルダの操作では配下の全アセットの参照が追随する。
// 書き換え対象は AssetReferences と同じ範囲（JSONに書かれた参照）で、
// スクリプト内の文字列リテラル（Scene.Load の遷移先など）は対象外。
// ただし .cs の名前変更では、クラス名＝ファイル名の規約を保つため
// class 宣言の名前だけを追随させる。
//
// 失敗時の扱い: 書き換え内容はすべて事前にメモリ上へ用意し、
// ファイル操作の後に原子書き込みで反映する。途中で失敗した場合は
// ファイルを元の場所へ戻し、書き換え済みファイルの原文を復元する
// （ロールバック）。ロールバック自体が失敗した場合は部分成功として
// 不整合なファイルを明示して報告する。
//
// 操作範囲はプロジェクト基準フォルダ配下の assets/ 配下と、
// scenes/ 直下のシーンファイルに限る。開いているシーンの削除と
// 開始シーンの削除は拒否する。ファイル操作自体は Undo の対象外で、
// 参照書き換えで現在のシーンが変わった場合は未保存状態になる。

// パスの対応付け。ファイルは旧→新の単一対応、フォルダは接頭辞対応。
struct AssetPathMapping {
    std::string oldPath;  // 旧パス（プロジェクト基準相対、'/'区切り）
    std::string newPath;  // 新パス（削除では空）
    bool isFolder = false;
    bool isDelete = false;
};

namespace assetops_detail {

// パスを要素に分解する。区切りを統一し、空要素と "." を捨て、
// ".." は直前の要素を畳む（畳めない場合は ".." として残す）。
inline std::vector<std::string> SplitPathElements(const std::string& path) {
    std::vector<std::string> elements;
    std::string current;
    const auto flush = [&elements, &current]() {
        if (current == "..") {
            if (!elements.empty() && elements.back() != "..") {
                elements.pop_back();
            } else {
                elements.push_back(current);
            }
        } else if (!current.empty() && current != ".") {
            elements.push_back(current);
        }
        current.clear();
    };
    for (char c : path) {
        if (c == '/' || c == '\\') {
            flush();
        } else {
            current.push_back(c);
        }
    }
    flush();
    return elements;
}

// 比較用の要素分解（ASCII小文字化する。既存のパス比較と同じ意味論）。
inline std::vector<std::string> SplitCompareElements(const std::string& path) {
    std::vector<std::string> elements = SplitPathElements(path);
    for (std::string& element : elements) {
        element = AssetPathToLowerAscii(element);
    }
    return elements;
}

inline std::string JoinElements(const std::vector<std::string>& elements, std::size_t begin,
                                std::size_t end) {
    std::string result;
    for (std::size_t i = begin; i < end && i < elements.size(); ++i) {
        if (!result.empty()) {
            result.push_back('/');
        }
        result += elements[i];
    }
    return result;
}

inline bool ElementsHavePrefix(const std::vector<std::string>& elements,
                               const std::vector<std::string>& prefix) {
    if (elements.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (elements[i] != prefix[i]) {
            return false;
        }
    }
    return true;
}

inline std::string ParentPathOf(const std::string& relativePath) {
    const std::vector<std::string> elements = SplitPathElements(relativePath);
    if (elements.size() <= 1) {
        return {};
    }
    return JoinElements(elements, 0, elements.size() - 1);
}

inline std::string FileNameOf(const std::string& relativePath) {
    const std::vector<std::string> elements = SplitPathElements(relativePath);
    return elements.empty() ? std::string{} : elements.back();
}

// 拡張子を除いたファイル名（.cs のクラス名判定用）。
inline std::string FileStemOf(const std::string& relativePath) {
    const std::string name = FileNameOf(relativePath);
    const std::size_t dot = name.rfind('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

inline std::filesystem::path FullPathOf(const std::filesystem::path& baseDir,
                                        const std::string& relativePath) {
    return baseDir /
           std::filesystem::path(std::u8string(relativePath.begin(), relativePath.end()));
}

// フルパスをプロジェクト基準の相対パス（UTF-8、'/'区切り）へ変換する。
// プロジェクト外の場合は false（判定は要素単位で行う）。
inline bool ToRelativeUtf8(const std::filesystem::path& baseDir,
                           const std::filesystem::path& fullPath, std::string& outRelative) {
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path relative = fs::relative(fullPath, baseDir, error);
    if (error || relative.empty() || relative.is_absolute()) {
        return false;
    }
    for (const fs::path& part : relative) {
        if (part == fs::path("..")) {
            return false; // プロジェクト外へ出る
        }
        break; // relative は先頭にのみ '..' が並ぶ
    }
    const std::u8string utf8 = relative.generic_u8string();
    outRelative.assign(utf8.begin(), utf8.end());
    return !outRelative.empty();
}

inline bool ReadTextFile(const std::filesystem::path& path, std::string& outText) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return false;
    }
    outText.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    return !stream.bad();
}

inline bool PathExists(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::exists(path, error) && !error;
}

inline bool PathIsDirectory(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::is_directory(path, error) && !error;
}

inline bool PathIsRegularFile(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) && !error;
}

// アセットのインポート設定ファイル（<アセット名>.meta.json）のフルパス。
inline std::filesystem::path ImportMetaFullPath(const std::filesystem::path& assetFullPath) {
    std::filesystem::path meta = assetFullPath;
    meta += L".meta.json";
    return meta;
}

// フォルダ配下の全ファイル（プロジェクト基準相対）を列挙する。
inline std::vector<std::string> ListFilesUnder(const std::filesystem::path& baseDir,
                                               const std::string& folderRelative) {
    namespace fs = std::filesystem;
    std::vector<std::string> files;
    std::error_code error;
    const fs::path root = FullPathOf(baseDir, folderRelative);
    for (auto it = fs::recursive_directory_iterator(
             root, fs::directory_options::skip_permission_denied, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        std::error_code statusError;
        if (!it->is_regular_file(statusError)) {
            continue;
        }
        std::string relative;
        if (ToRelativeUtf8(baseDir, it->path(), relative)) {
            files.push_back(relative);
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

// フォルダ内に同名（大文字小文字を区別しない）の項目があるか。
// excludeRelative は自分自身を除くための指定（大小文字だけの改名用）。
inline bool NameExistsInFolder(const std::filesystem::path& baseDir,
                               const std::string& folderRelative, const std::string& name,
                               const std::string& excludeRelative) {
    namespace fs = std::filesystem;
    const std::string lowerName = AssetPathToLowerAscii(name);
    std::error_code error;
    const fs::path dir = FullPathOf(baseDir, folderRelative);
    for (auto it = fs::directory_iterator(dir, error);
         !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::u8string entryName = it->path().filename().u8string();
        if (AssetPathToLowerAscii(std::string(entryName.begin(), entryName.end())) != lowerName) {
            continue;
        }
        std::string relative;
        // 自分自身の除外は完全一致で行う（大小文字だけ違う同名ファイルは
        // 衝突として扱う。Windowsでは共存できないが判定を厳密にする）。
        if (!excludeRelative.empty() && ToRelativeUtf8(baseDir, it->path(), relative) &&
            relative == excludeRelative) {
            continue; // 自分自身
        }
        return true;
    }
    return false;
}

// 参照検索用にテキストを正規化する（小文字化・区切り統一・連続区切りの畳み込み）。
// JSON内の "\\" エスケープも区切りとして拾えるようにする。
inline std::string NormalizeTextForReferenceSearch(const std::string& text) {
    std::string normalized;
    normalized.reserve(text.size());
    bool lastWasSlash = false;
    for (char c : text) {
        char out = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        if (out == '\\') {
            out = '/';
        }
        if (out == '/') {
            if (lastWasSlash) {
                continue;
            }
            lastWasSlash = true;
        } else {
            lastWasSlash = false;
        }
        normalized.push_back(out);
    }
    return normalized;
}

// 生テキストが対象パスを参照している可能性があるか（パース不能ファイル用）。
inline bool TextMayReferencePath(const std::string& text, const AssetPathMapping& mapping) {
    const std::string needle = NormalizeTextForReferenceSearch(mapping.oldPath);
    if (needle.empty()) {
        return false;
    }
    const std::string haystack = NormalizeTextForReferenceSearch(text);
    if (mapping.isFolder) {
        return haystack.find(needle + "/") != std::string::npos ||
               haystack.find(needle + "\"") != std::string::npos;
    }
    return haystack.find(needle) != std::string::npos;
}

} // namespace assetops_detail

// 親フォルダの相対パス（EditorScene のメニュー組み立て用）。
inline std::string AssetParentPath(const std::string& relativePath) {
    return assetops_detail::ParentPathOf(relativePath);
}

// パスがマッピングの対象に一致するか（削除対象の判定にも使う）。
inline bool AssetPathMatchesMapping(const AssetPathMapping& mapping, const std::string& path) {
    if (path.empty() || mapping.oldPath.empty()) {
        return false;
    }
    const std::vector<std::string> elements = assetops_detail::SplitCompareElements(path);
    const std::vector<std::string> oldElements =
        assetops_detail::SplitCompareElements(mapping.oldPath);
    if (oldElements.empty()) {
        return false;
    }
    for (const std::string& element : elements) {
        if (element == "..") {
            return false; // プロジェクト外を指す参照は触らない
        }
    }
    if (mapping.isFolder) {
        return assetops_detail::ElementsHavePrefix(elements, oldElements);
    }
    return elements == oldElements;
}

// パス1件をマッピングで書き換える。書き換わったら true。
// フォルダ配下では接尾辞の元の表記（大小文字）を保つ。
inline bool RemapAssetPath(const AssetPathMapping& mapping, std::string& path) {
    if (mapping.isDelete || mapping.newPath.empty()) {
        return false;
    }
    if (!AssetPathMatchesMapping(mapping, path)) {
        return false;
    }
    if (!mapping.isFolder) {
        path = mapping.newPath;
        return true;
    }
    const std::vector<std::string> raw = assetops_detail::SplitPathElements(path);
    const std::size_t prefixCount =
        assetops_detail::SplitCompareElements(mapping.oldPath).size();
    std::string result = mapping.newPath;
    if (raw.size() > prefixCount) {
        result += "/";
        result += assetops_detail::JoinElements(raw, prefixCount, raw.size());
    }
    path = result;
    return true;
}

namespace assetops_detail {

inline void RemapJsonStringField(nlohmann::json& object, const char* key,
                                 const AssetPathMapping& mapping, int& count) {
    if (!object.is_object()) {
        return;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) {
        return;
    }
    std::string value = it->get<std::string>();
    if (RemapAssetPath(mapping, value)) {
        *it = value;
        ++count;
    }
}

inline void CountJsonStringField(const nlohmann::json& object, const char* key,
                                 const AssetPathMapping& mapping, int& count) {
    if (!object.is_object()) {
        return;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) {
        return;
    }
    if (AssetPathMatchesMapping(mapping, it->get<std::string>())) {
        ++count;
    }
}

// シーン/プレハブJSON内のパス項目を走査する（Scene::Serialize のキー構成）。
// rewrite が true なら書き換え、false なら一致件数だけ数える。
// 対象外のキーや未知の項目には触らないため、手編集されたファイルでも
// 内容を壊さずにパスだけを追随させられる。
inline int WalkSceneJsonAssetPaths(nlohmann::json& root, const AssetPathMapping& mapping,
                                   bool rewrite) {
    int count = 0;
    const auto field = [&mapping, &count, rewrite](nlohmann::json& object, const char* key) {
        if (rewrite) {
            RemapJsonStringField(object, key, mapping, count);
        } else {
            CountJsonStringField(object, key, mapping, count);
        }
    };
    if (!root.is_object()) {
        return 0;
    }
    const auto skyIt = root.find("sky");
    if (skyIt != root.end()) {
        field(*skyIt, "texture");
    }
    const auto entitiesIt = root.find("entities");
    if (entitiesIt == root.end() || !entitiesIt->is_array()) {
        return count;
    }
    for (nlohmann::json& entity : *entitiesIt) {
        if (!entity.is_object()) {
            continue;
        }
        field(entity, "prefab");
        const auto meshIt = entity.find("mesh");
        if (meshIt != entity.end()) {
            field(*meshIt, "texture");
            field(*meshIt, "model");
            field(*meshIt, "emissiveTexture");
            field(*meshIt, "normalTexture");
            field(*meshIt, "roughnessTexture");
            field(*meshIt, "metallicTexture");
            field(*meshIt, "ambientOcclusionTexture");
            field(*meshIt, "material");
        }
        const auto spriteIt = entity.find("sprite");
        if (spriteIt != entity.end()) {
            field(*spriteIt, "texture");
        }
        const auto textIt = entity.find("text");
        if (textIt != entity.end()) {
            field(*textIt, "font");
        }
        const auto audioIt = entity.find("audio");
        if (audioIt != entity.end()) {
            field(*audioIt, "clip");
        }
        const auto particleIt = entity.find("particle");
        if (particleIt != entity.end()) {
            field(*particleIt, "texture");
        }
        const auto scriptIt = entity.find("script");
        if (scriptIt != entity.end()) {
            field(*scriptIt, "path");
        }
        const auto animatorIt = entity.find("animator");
        if (animatorIt != entity.end() && animatorIt->is_object()) {
            field(*animatorIt, "motion");
            const auto statesIt = animatorIt->find("states");
            if (statesIt != animatorIt->end() && statesIt->is_array()) {
                for (nlohmann::json& state : *statesIt) {
                    field(state, "motion");
                }
            }
        }
        const auto uiIt = entity.find("ui");
        if (uiIt != entity.end()) {
            field(*uiIt, "texture");
            field(*uiIt, "font");
        }
    }
    return count;
}

// マテリアルJSON内のテクスチャパス項目を走査する（Material::MaterialToJson
// のキー構成）。rewrite が true なら書き換え、false なら件数だけ数える。
inline int WalkMaterialJsonAssetPaths(nlohmann::json& root, const AssetPathMapping& mapping,
                                      bool rewrite) {
    int count = 0;
    if (!root.is_object()) {
        return 0;
    }
    const auto field = [&mapping, &count, rewrite](nlohmann::json& object, const char* key) {
        if (rewrite) {
            RemapJsonStringField(object, key, mapping, count);
        } else {
            CountJsonStringField(object, key, mapping, count);
        }
    };
    field(root, "baseColorTexture");
    field(root, "normalTexture");
    field(root, "roughnessTexture");
    field(root, "metallicTexture");
    field(root, "ambientOcclusionTexture");
    field(root, "emissiveTexture");
    return count;
}

} // namespace assetops_detail

// シーン/プレハブJSONテキスト内のパスを書き換える。
// パースできない場合は false（呼び出し側で参照可能性を判定する）。
inline bool RewriteSceneJsonText(const std::string& text, const AssetPathMapping& mapping,
                                 std::string& outText, int& outCount) {
    nlohmann::json root = nlohmann::json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return false;
    }
    outCount = assetops_detail::WalkSceneJsonAssetPaths(root, mapping, true);
    outText = root.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    return true;
}

// シーン/プレハブJSONテキスト内の対象への参照件数を数える（削除警告用）。
inline bool CountSceneJsonReferences(const std::string& text, const AssetPathMapping& mapping,
                                     int& outCount) {
    nlohmann::json root = nlohmann::json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return false;
    }
    outCount = assetops_detail::WalkSceneJsonAssetPaths(root, mapping, false);
    return true;
}

// マテリアルJSONテキスト内のテクスチャパスを書き換える。
// パースできない場合は false。
inline bool RewriteMaterialJsonText(const std::string& text, const AssetPathMapping& mapping,
                                    std::string& outText, int& outCount) {
    nlohmann::json root = nlohmann::json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return false;
    }
    outCount = assetops_detail::WalkMaterialJsonAssetPaths(root, mapping, true);
    outText = root.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    return true;
}

// マテリアルJSONテキスト内の対象への参照件数を数える（削除警告用）。
inline bool CountMaterialJsonReferences(const std::string& text,
                                        const AssetPathMapping& mapping, int& outCount) {
    nlohmann::json root = nlohmann::json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return false;
    }
    outCount = assetops_detail::WalkMaterialJsonAssetPaths(root, mapping, false);
    return true;
}

// メモリ上のシーンのパス項目を書き換える（現在のシーンの追随用）。
inline int RemapSceneAssetPaths(Engine::Scene& scene, const AssetPathMapping& mapping) {
    int count = 0;
    const auto remap = [&mapping, &count](std::string& path) {
        if (RemapAssetPath(mapping, path)) {
            ++count;
        }
    };
    remap(scene.sky.texturePath);
    for (Engine::Entity& entity : scene.GetEntities()) {
        remap(entity.prefabPath);
        if (entity.meshRenderer) {
            remap(entity.meshRenderer->texturePath);
            remap(entity.meshRenderer->modelPath);
            remap(entity.meshRenderer->emissiveTexturePath);
            remap(entity.meshRenderer->normalTexturePath);
            remap(entity.meshRenderer->roughnessTexturePath);
            remap(entity.meshRenderer->metallicTexturePath);
            remap(entity.meshRenderer->ambientOcclusionTexturePath);
            remap(entity.meshRenderer->materialPath);
        }
        if (entity.spriteRenderer) {
            remap(entity.spriteRenderer->texturePath);
        }
        if (entity.textRenderer) {
            remap(entity.textRenderer->fontPath);
        }
        if (entity.audioSource) {
            remap(entity.audioSource->clipPath);
        }
        if (entity.particleEmitter) {
            remap(entity.particleEmitter->texturePath);
        }
        if (entity.script) {
            remap(entity.script->scriptPath);
        }
        if (entity.animator) {
            remap(entity.animator->motionPath);
            for (Engine::AnimationState& state : entity.animator->states) {
                remap(state.motionPath);
            }
        }
        if (entity.uiElement) {
            remap(entity.uiElement->texturePath);
            remap(entity.uiElement->fontPath);
        }
    }
    return count;
}

// メモリ上のシーンから対象への参照件数を数える（削除警告用）。
inline int CountSceneAssetReferences(const Engine::Scene& scene,
                                     const AssetPathMapping& mapping) {
    int count = 0;
    for (const AssetReferenceRecord& record : CollectSceneReferences(scene)) {
        if (AssetPathMatchesMapping(mapping, record.assetPath)) {
            ++count;
        }
    }
    return count;
}

// ファイル/フォルダ名として使えるか検査する（Windowsの規則に合わせる）。
inline bool ValidateAssetName(const std::string& name, std::string& outError) {
    outError.clear();
    if (name.empty()) {
        outError = "The name is empty.";
        return false;
    }
    if (name.size() > 255) {
        outError = "The name is too long.";
        return false;
    }
    if (name == "." || name == "..") {
        outError = "The name cannot be '.' or '..'.";
        return false;
    }
    if (name.front() == ' ' || name.back() == ' ' || name.back() == '.') {
        outError = "The name cannot start or end with a space, or end with a dot.";
        return false;
    }
    for (char c : name) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x20 || uc == 0x7f) {
            outError = "The name contains a control character.";
            return false;
        }
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' ||
            c == '|' || c == '?' || c == '*') {
            outError = "The name cannot contain < > : \" / \\ | ? *";
            return false;
        }
    }
    // Windowsの予約名（拡張子を除いた部分で判定する）。
    const std::size_t dot = name.find('.');
    const std::string stem =
        AssetPathToLowerAscii(dot == std::string::npos ? name : name.substr(0, dot));
    static const char* const kReservedNames[] = {
        "con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4", "com5",
        "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5",
        "lpt6", "lpt7", "lpt8", "lpt9",
    };
    for (const char* reserved : kReservedNames) {
        if (stem == reserved) {
            outError = "The name is reserved by Windows.";
            return false;
        }
    }
    return true;
}

// 改名後のファイル名を検査する。シーンとプレハブは拡張子を外すと
// 一覧から消えてしまうため、拡張子の維持を必須にする。
inline bool ValidateRenamedFileName(const std::string& oldRelativePath,
                                    const std::string& newName, std::string& outError) {
    if (!ValidateAssetName(newName, outError)) {
        return false;
    }
    const AssetKind oldKind = ClassifyAssetPath(oldRelativePath);
    if (oldKind == AssetKind::Scene && ClassifyAssetPath(newName) != AssetKind::Scene) {
        outError = "Scene files must keep the .json extension.";
        return false;
    }
    if (oldKind == AssetKind::Prefab && ClassifyAssetPath(newName) != AssetKind::Prefab) {
        outError = "Prefab files must keep the .prefab.json extension.";
        return false;
    }
    if (oldKind == AssetKind::Material && ClassifyAssetPath(newName) != AssetKind::Material) {
        outError = "Material files must keep the .material.json extension.";
        return false;
    }
    return true;
}

namespace assetops_detail {

inline bool IsScriptIdentifierChar(char c, bool first) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc >= 0x80) {
        return true; // UTF-8の多バイト文字は識別子として許容する
    }
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_') {
        return true;
    }
    return !first && c >= '0' && c <= '9';
}

inline bool IsValidScriptClassName(const std::string& name) {
    if (name.empty() || !IsScriptIdentifierChar(name.front(), true)) {
        return false;
    }
    for (std::size_t i = 1; i < name.size(); ++i) {
        if (!IsScriptIdentifierChar(name[i], false)) {
            return false;
        }
    }
    return true;
}

// .cs 内の class <oldStem> 宣言を <newStem> へ置き換える。
// コメントと文字列リテラルの中は読み飛ばす。置き換えたら true。
inline bool RenameScriptClassInText(std::string& text, const std::string& oldStem,
                                    const std::string& newStem) {
    const std::size_t size = text.size();
    std::size_t i = 0;
    const auto isIdent = [](char c) {
        const unsigned char uc = static_cast<unsigned char>(c);
        return uc >= 0x80 || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
               (c >= '0' && c <= '9') || c == '_';
    };
    while (i < size) {
        const char c = text[i];
        if (c == '/' && i + 1 < size && text[i + 1] == '/') {
            while (i < size && text[i] != '\n') {
                ++i;
            }
            continue;
        }
        if (c == '/' && i + 1 < size && text[i + 1] == '*') {
            i += 2;
            while (i + 1 < size && !(text[i] == '*' && text[i + 1] == '/')) {
                ++i;
            }
            i = std::min(size, i + 2);
            continue;
        }
        if (c == '"') {
            ++i;
            while (i < size && text[i] != '"') {
                if (text[i] == '\\' && i + 1 < size) {
                    ++i;
                }
                ++i;
            }
            if (i < size) {
                ++i;
            }
            continue;
        }
        if (isIdent(c)) {
            const std::size_t wordBegin = i;
            while (i < size && isIdent(text[i])) {
                ++i;
            }
            if (text.substr(wordBegin, i - wordBegin) != "class") {
                continue;
            }
            // class の後ろの空白を読み飛ばしてクラス名を見る。
            std::size_t nameBegin = i;
            while (nameBegin < size && (text[nameBegin] == ' ' || text[nameBegin] == '\t' ||
                                        text[nameBegin] == '\r' || text[nameBegin] == '\n')) {
                ++nameBegin;
            }
            std::size_t nameEnd = nameBegin;
            while (nameEnd < size && isIdent(text[nameEnd])) {
                ++nameEnd;
            }
            if (text.substr(nameBegin, nameEnd - nameBegin) == oldStem) {
                text.replace(nameBegin, nameEnd - nameBegin, newStem);
                return true;
            }
            i = nameEnd; // 別のクラス宣言だった場合は探索を続ける
            continue;
        }
        ++i;
    }
    return false;
}

// 操作対象として扱えるパスか（assets/ 配下、または scenes/ 直下のシーン）。
inline bool IsOperableAssetPath(const std::string& normalizedRelative, bool isFolder,
                                std::string& outError) {
    const std::vector<std::string> elements = SplitCompareElements(normalizedRelative);
    if (elements.empty()) {
        outError = "Invalid path.";
        return false;
    }
    if (elements.front() == ".mudx") {
        outError = "Editor data files cannot be changed here.";
        return false;
    }
    if (elements.size() == 1) {
        outError = "This item cannot be renamed, moved, or deleted.";
        return false; // assets / scenes / project.json 等のルート項目
    }
    if (elements.front() == "assets") {
        return true;
    }
    if (!isFolder && elements.front() == "scenes" && elements.size() == 2 &&
        ClassifyAssetPath(normalizedRelative) == AssetKind::Scene) {
        return true;
    }
    outError = "Only files under assets/ and scene files under scenes/ can be changed.";
    return false;
}

// 移動先として扱えるパスか。シーンファイルは scenes/ 直下から出せない
// （シーン一覧と開始シーンの前提が崩れるため）。
inline bool IsOperableDestination(const std::string& normalizedNew, bool isFolder,
                                  const std::string& normalizedOld, std::string& outError) {
    const std::vector<std::string> elements = SplitCompareElements(normalizedNew);
    if (elements.size() < 2) {
        outError = "Assets can only be placed under assets/.";
        return false;
    }
    const std::vector<std::string> oldElements = SplitCompareElements(normalizedOld);
    const bool oldIsSceneFile = !isFolder && oldElements.size() == 2 &&
                                oldElements.front() == "scenes" &&
                                ClassifyAssetPath(normalizedOld) == AssetKind::Scene;
    if (oldIsSceneFile) {
        if (elements.front() == "scenes" && elements.size() == 2) {
            return true;
        }
        outError = "Scene files must stay in the scenes folder.";
        return false;
    }
    if (elements.front() == "assets") {
        return true;
    }
    outError = "Assets can only be placed under assets/.";
    return false;
}

// 書き換え1件分の準備（実行前にメモリ上へ用意する）。
struct PreparedRewrite {
    std::string relativePath; // 旧基準の相対パス（報告用）
    std::filesystem::path fullPathOld;
    std::filesystem::path fullPathNew; // 書き込み先（移動後は新パス）
    std::string originalText;
    std::string newText;
    int referenceCount = 0;
};

// 自動保存ファイル1件分の書き換え準備（失敗は警告に留める）。
struct PreparedAutosaveRewrite {
    std::filesystem::path oldFile;
    std::filesystem::path newFile;
    std::string originalText;
    std::string newText;
    std::string scenePath; // 報告用（新しいシーン相対パス）
};

// 参照走査対象ファイルの一覧（現在のシーンファイルを必ず含める）。
inline std::vector<AssetReferenceFileEntry> CollectRewriteTargetFiles(
    const std::filesystem::path& baseDir, bool projectOpen,
    const std::string& currentSceneRelative) {
    std::vector<AssetReferenceFileEntry> entries = EnumerateAssetReferenceFiles(
        baseDir, projectOpen,
        [&baseDir](const std::filesystem::path& fullPath, std::string& outRelative) {
            return ToRelativeUtf8(baseDir, fullPath, outRelative);
        });
    // 現在のシーンファイルは走査範囲外（scenes/ 以外）にあっても書き換える。
    std::string currentNormalized;
    if (!currentSceneRelative.empty() &&
        NormalizeProjectRelativePath(currentSceneRelative, currentNormalized)) {
        bool found = false;
        for (const AssetReferenceFileEntry& entry : entries) {
            if (IsSamePrefabPath(entry.relativePath, currentNormalized)) {
                found = true;
                break;
            }
        }
        const std::filesystem::path currentFull = FullPathOf(baseDir, currentNormalized);
        if (!found && PathIsRegularFile(currentFull)) {
            AssetReferenceFileEntry entry;
            entry.relativePath = currentNormalized;
            entry.isPrefab = false;
            entry.fullPath = currentFull;
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}

// プロジェクト内のマテリアルファイル（.material.json）の一覧。
// エディタの作業フォルダ（.mudx）は走査しない。
inline std::vector<std::string> EnumerateMaterialFiles(
    const std::filesystem::path& baseDir) {
    namespace fs = std::filesystem;
    std::vector<std::string> files;
    std::error_code error;
    fs::recursive_directory_iterator it(baseDir, fs::directory_options::skip_permission_denied,
                                        error);
    const fs::recursive_directory_iterator end;
    for (; it != end; it.increment(error)) {
        if (error) {
            error.clear();
            continue;
        }
        std::error_code entryError;
        if (it->is_directory(entryError)) {
            if (it->path().filename().string() == ".mudx") {
                it.disable_recursion_pending();
            }
            continue;
        }
        std::string relative;
        if (ToRelativeUtf8(baseDir, it->path(), relative) &&
            ClassifyAssetPath(relative) == AssetKind::Material) {
            files.push_back(relative);
        }
    }
    return files;
}

} // namespace assetops_detail

// アセット操作の実行文脈（EditorScene が組み立てる）。
struct AssetOperationContext {
    std::filesystem::path baseDir; // プロジェクト基準フォルダ
    bool projectOpen = false;
    std::string currentSceneRelative;            // 開いているシーン（無ければ空）
    const Engine::Scene* currentScene = nullptr; // 参照件数の集計用（読み取り専用）
};

// アセット操作の結果（EditorScene が後処理と表示に使う）。
struct AssetOperationResult {
    bool success = false;
    bool partialFailure = false;      // ロールバックできず部分的に反映された
    bool targetAtNewLocation = false; // 対象が新パスにある（追随判定用）
    std::string message;              // ユーザー向け結果文（英語）
    AssetPathMapping mapping;
    int rewrittenReferenceCount = 0;
    int rewrittenFileCount = 0;
    std::vector<std::string> rewrittenFiles;
    std::vector<std::string> warnings;
    std::vector<std::string> affectedOldPaths; // キャッシュ無効化用
    std::vector<std::string> affectedNewPaths;
    bool currentSceneMoved = false;         // 開いているシーン自体が移動した
    bool currentSceneFileRewritten = false; // 現在シーンファイルを書き換えた
    std::string currentSceneDiskText;       // 書き換え後の現在シーンファイル内容
    bool startSceneChanged = false;
    bool scriptClassRenamed = false;
};

namespace assetops_detail {

// 名前変更と移動の共通処理（newRelative は移動先の相対パス）。
inline AssetOperationResult ExecuteRenameOrMove(const AssetOperationContext& ctx,
                                                const std::string& targetRelative,
                                                bool isFolder, const std::string& newRelative,
                                                const char* verbPast) {
    namespace fs = std::filesystem;
    AssetOperationResult result;
    std::string oldNormalized;
    std::string newNormalized;
    if (!NormalizeProjectRelativePath(targetRelative, oldNormalized) ||
        !NormalizeProjectRelativePath(newRelative, newNormalized)) {
        result.message = "The path is outside the project folder.";
        return result;
    }
    result.mapping.oldPath = oldNormalized;
    result.mapping.newPath = newNormalized;
    result.mapping.isFolder = isFolder;
    const AssetPathMapping& mapping = result.mapping;

    std::string scopeError;
    if (!IsOperableAssetPath(oldNormalized, isFolder, scopeError) ||
        !IsOperableDestination(newNormalized, isFolder, oldNormalized, scopeError)) {
        result.message = scopeError;
        return result;
    }
    if (oldNormalized == newNormalized) {
        result.message = "The name is unchanged.";
        return result;
    }
    const fs::path oldFull = FullPathOf(ctx.baseDir, oldNormalized);
    const fs::path newFull = FullPathOf(ctx.baseDir, newNormalized);
    if (isFolder ? !PathIsDirectory(oldFull) : !PathIsRegularFile(oldFull)) {
        result.message = "'" + oldNormalized + "' no longer exists.";
        return result;
    }
    // フォルダを自身の配下へは移動できない（大小文字だけの改名は除く）。
    if (isFolder) {
        const std::vector<std::string> oldElements = SplitCompareElements(oldNormalized);
        const std::vector<std::string> newElements = SplitCompareElements(newNormalized);
        if (newElements.size() > oldElements.size() &&
            ElementsHavePrefix(newElements, oldElements)) {
            result.message = "A folder cannot be moved into itself.";
            return result;
        }
    }
    const std::string newParent = ParentPathOf(newNormalized);
    if (!PathIsDirectory(FullPathOf(ctx.baseDir, newParent))) {
        result.message = "The destination folder does not exist.";
        return result;
    }
    // 名前が変わる場合は名前の規則を検査する（ダイアログ側でも検査済み）。
    const std::string oldName = FileNameOf(oldNormalized);
    const std::string newName = FileNameOf(newNormalized);
    if (oldName != newName) {
        std::string nameError;
        const bool nameOk = isFolder ? ValidateAssetName(newName, nameError)
                                     : ValidateRenamedFileName(oldNormalized, newName, nameError);
        if (!nameOk) {
            result.message = nameError;
            return result;
        }
    }
    if (NameExistsInFolder(ctx.baseDir, newParent, newName, oldNormalized)) {
        result.message =
            "An item with the same name already exists in the destination folder.";
        return result;
    }

    result.affectedOldPaths =
        isFolder ? ListFilesUnder(ctx.baseDir, oldNormalized)
                 : std::vector<std::string>{oldNormalized};
    for (const std::string& oldPath : result.affectedOldPaths) {
        std::string remapped = oldPath;
        if (RemapAssetPath(mapping, remapped)) {
            result.affectedNewPaths.push_back(remapped);
        }
    }

    // ---- 事前準備: 書き換え内容をすべてメモリ上へ用意する ----
    std::vector<PreparedRewrite> rewrites;
    std::vector<PreparedAutosaveRewrite> autosaveRewrites;
    std::string currentSceneNewText;
    bool currentSceneRewritten = false;

    // project.json の開始シーン追随。
    if (ctx.projectOpen) {
        const fs::path projectFile = ctx.baseDir / "project.json";
        Engine::ProjectSettings settings;
        if (!Engine::LoadProjectSettings(projectFile, settings)) {
            result.message = "project.json could not be read. The operation was canceled.";
            return result;
        }
        std::string remappedStart = settings.startScene;
        if (RemapAssetPath(mapping, remappedStart)) {
            std::string originalText;
            if (!ReadTextFile(projectFile, originalText)) {
                result.message = "project.json could not be read. The operation was canceled.";
                return result;
            }
            // 未知の項目を落とさないよう、startScene だけをJSON上で書き換える。
            nlohmann::json projectJson =
                nlohmann::json::parse(originalText, nullptr, false);
            if (projectJson.is_discarded() || !projectJson.is_object()) {
                result.message = "project.json could not be read. The operation was canceled.";
                return result;
            }
            projectJson["startScene"] = remappedStart;
            PreparedRewrite rewrite;
            rewrite.relativePath = "project.json";
            rewrite.fullPathOld = projectFile;
            rewrite.fullPathNew = projectFile;
            rewrite.originalText = originalText;
            rewrite.newText =
                projectJson.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
            rewrite.referenceCount = 1;
            rewrites.push_back(std::move(rewrite));
            result.startSceneChanged = true;
        }
    }

    // シーン・プレハブの参照書き換え。
    const std::vector<AssetReferenceFileEntry> entries =
        CollectRewriteTargetFiles(ctx.baseDir, ctx.projectOpen, ctx.currentSceneRelative);
    for (const AssetReferenceFileEntry& entry : entries) {
        std::string text;
        if (!ReadTextFile(entry.fullPath, text)) {
            result.message =
                "Could not read '" + entry.relativePath + "'. The operation was canceled.";
            return result;
        }
        std::string newText;
        int count = 0;
        if (!RewriteSceneJsonText(text, mapping, newText, count)) {
            if (TextMayReferencePath(text, mapping)) {
                result.message = "'" + entry.relativePath +
                                 "' could not be parsed and may reference the asset. "
                                 "The operation was canceled.";
                return result;
            }
            result.warnings.push_back("'" + entry.relativePath +
                                      "' could not be parsed; it does not appear to "
                                      "reference the asset.");
            continue;
        }
        if (count == 0) {
            continue;
        }
        std::string remappedRelative = entry.relativePath;
        RemapAssetPath(mapping, remappedRelative);
        PreparedRewrite rewrite;
        rewrite.relativePath = entry.relativePath;
        rewrite.fullPathOld = entry.fullPath;
        rewrite.fullPathNew = FullPathOf(ctx.baseDir, remappedRelative);
        rewrite.originalText = text;
        rewrite.newText = newText;
        rewrite.referenceCount = count;
        rewrites.push_back(std::move(rewrite));
        std::string currentNormalized;
        if (!ctx.currentSceneRelative.empty() &&
            NormalizeProjectRelativePath(ctx.currentSceneRelative, currentNormalized) &&
            IsSamePrefabPath(entry.relativePath, currentNormalized)) {
            currentSceneRewritten = true;
            currentSceneNewText = newText;
        }
    }

    // マテリアルファイル内のテクスチャ参照の書き換え。
    for (const std::string& materialRelative : EnumerateMaterialFiles(ctx.baseDir)) {
        const fs::path materialFull = FullPathOf(ctx.baseDir, materialRelative);
        std::string text;
        if (!ReadTextFile(materialFull, text)) {
            result.message = "Could not read '" + materialRelative +
                             "'. The operation was canceled.";
            return result;
        }
        std::string newText;
        int count = 0;
        if (!RewriteMaterialJsonText(text, mapping, newText, count)) {
            if (TextMayReferencePath(text, mapping)) {
                result.message = "'" + materialRelative +
                                 "' could not be parsed and may reference the asset. "
                                 "The operation was canceled.";
                return result;
            }
            result.warnings.push_back("'" + materialRelative +
                                      "' could not be parsed; it does not appear to "
                                      "reference the asset.");
            continue;
        }
        if (count == 0) {
            continue;
        }
        std::string remappedRelative = materialRelative;
        RemapAssetPath(mapping, remappedRelative);
        PreparedRewrite rewrite;
        rewrite.relativePath = materialRelative;
        rewrite.fullPathOld = materialFull;
        rewrite.fullPathNew = FullPathOf(ctx.baseDir, remappedRelative);
        rewrite.originalText = text;
        rewrite.newText = newText;
        rewrite.referenceCount = count;
        rewrites.push_back(std::move(rewrite));
    }

    // .cs の改名では class 宣言も追随させる（クラス名＝ファイル名の規約）。
    if (!isFolder && ClassifyAssetPath(oldNormalized) == AssetKind::Script) {
        const std::string oldStem = FileStemOf(oldNormalized);
        const std::string newStem = FileStemOf(newNormalized);
        if (oldStem != newStem) {
            std::string scriptText;
            if (!ReadTextFile(oldFull, scriptText)) {
                result.message =
                    "Could not read '" + oldNormalized + "'. The operation was canceled.";
                return result;
            }
            if (!IsValidScriptClassName(newStem)) {
                result.warnings.push_back(
                    "The new file name is not a valid C# class name; the class "
                    "declaration was not updated.");
            } else {
                std::string updatedText = scriptText;
                if (RenameScriptClassInText(updatedText, oldStem, newStem)) {
                    PreparedRewrite rewrite;
                    rewrite.relativePath = oldNormalized;
                    rewrite.fullPathOld = oldFull;
                    rewrite.fullPathNew = newFull;
                    rewrite.originalText = scriptText;
                    rewrite.newText = updatedText;
                    rewrite.referenceCount = 0;
                    rewrites.push_back(std::move(rewrite));
                    result.scriptClassRenamed = true;
                } else {
                    result.warnings.push_back("Class '" + oldStem +
                                              "' was not found in the script; update the "
                                              "class name manually.");
                }
            }
        }
    }

    // 自動保存ファイル内の参照追随（失敗は警告に留める）。
    {
        const fs::path autosaveDir = ctx.baseDir / L".mudx" / L"autosave";
        for (const fs::path& autosaveFile : ListAutosaveFiles(autosaveDir)) {
            std::string text;
            AutosaveMeta meta;
            std::string sceneJson;
            if (!ReadTextFile(autosaveFile, text) || !ParseAutosaveFile(text, meta, sceneJson)) {
                continue;
            }
            std::string newSceneJson;
            int count = 0;
            if (!RewriteSceneJsonText(sceneJson, mapping, newSceneJson, count)) {
                result.warnings.push_back(
                    "Autosave data could not be parsed and was left unchanged.");
                continue;
            }
            std::string remappedScenePath = meta.scenePath;
            const bool scenePathChanged = RemapAssetPath(mapping, remappedScenePath);
            if (count == 0 && !scenePathChanged) {
                continue;
            }
            meta.scenePath = remappedScenePath;
            const std::string newText = SerializeAutosaveFile(meta, newSceneJson);
            if (newText.empty()) {
                result.warnings.push_back(
                    "Autosave data could not be updated and was left unchanged.");
                continue;
            }
            PreparedAutosaveRewrite rewrite;
            rewrite.oldFile = autosaveFile;
            rewrite.newFile = AutosaveFilePathFor(ctx.baseDir, remappedScenePath);
            rewrite.originalText = text;
            rewrite.newText = newText;
            rewrite.scenePath = remappedScenePath;
            autosaveRewrites.push_back(std::move(rewrite));
        }
    }

    // ---- ファイル操作の実行 ----
    const bool caseOnlyRename = IsSamePrefabPath(oldNormalized, newNormalized);
    const auto renamePath = [](const fs::path& from, const fs::path& to) {
        std::error_code error;
        fs::rename(from, to, error);
        return !error;
    };
    const auto moveTarget = [&renamePath, caseOnlyRename](const fs::path& from,
                                                          const fs::path& to) {
        if (!caseOnlyRename) {
            return renamePath(from, to);
        }
        // 大文字小文字だけの変更は一時名を経由する（Windows対策）。
        fs::path tempPath = to;
        tempPath.concat(".mudx-rename-tmp");
        int suffix = 0;
        while (PathExists(tempPath)) {
            tempPath = to;
            tempPath.concat(".mudx-rename-tmp" + std::to_string(++suffix));
        }
        if (!renamePath(from, tempPath)) {
            return false;
        }
        if (!renamePath(tempPath, to)) {
            renamePath(tempPath, from); // 戻せる範囲で戻す
            return false;
        }
        return true;
    };
    if (!moveTarget(oldFull, newFull)) {
        result.message = "Could not move '" + oldNormalized + "'. The file may be in use.";
        return result;
    }
    result.targetAtNewLocation = true;

    // インポート設定（.meta.json）も追随させる（フォルダ移動では配下の
    // metaが一緒に移動するため、ファイル単体の場合だけ）。
    bool metaMoved = false;
    if (!isFolder) {
        const fs::path oldMeta = ImportMetaFullPath(oldFull);
        const fs::path newMeta = ImportMetaFullPath(newFull);
        if (PathIsRegularFile(oldMeta)) {
            // 移動先に残った孤児metaは上書きする（古い設定を残さない）。
            if (PathExists(newMeta)) {
                std::error_code removeError;
                fs::remove(newMeta, removeError);
            }
            metaMoved = moveTarget(oldMeta, newMeta);
            if (!metaMoved) {
                result.warnings.push_back(
                    "The import settings (.meta.json) could not be moved.");
            }
        }
    }

    // ---- 書き換えの反映（失敗したらロールバック） ----
    std::size_t writtenCount = 0;
    std::string failedFile;
    for (const PreparedRewrite& rewrite : rewrites) {
        if (!WriteFileAtomically(rewrite.fullPathNew, rewrite.newText)) {
            failedFile = rewrite.relativePath;
            break;
        }
        ++writtenCount;
    }
    if (!failedFile.empty()) {
        // ロールバック: 対象を戻してから書き換え済みファイルの原文を復元する。
        const bool movedBack = moveTarget(newFull, oldFull);
        result.targetAtNewLocation = !movedBack;
        if (metaMoved && movedBack) {
            moveTarget(ImportMetaFullPath(newFull), ImportMetaFullPath(oldFull));
        }
        std::vector<std::string> restoreFailures;
        for (std::size_t i = 0; i < writtenCount; ++i) {
            if (!WriteFileAtomically(rewrites[i].fullPathOld, rewrites[i].originalText)) {
                restoreFailures.push_back(rewrites[i].relativePath);
            }
        }
        if (movedBack && restoreFailures.empty()) {
            result.message = "Could not update '" + failedFile +
                             "'. The operation was canceled and all files were restored.";
        } else {
            result.partialFailure = true;
            result.message = "Could not update '" + failedFile +
                             "', and rollback did not fully succeed. The asset is now at '" +
                             (result.targetAtNewLocation ? newNormalized : oldNormalized) + "'.";
            if (!restoreFailures.empty()) {
                result.message += " Check these files:";
                for (const std::string& failed : restoreFailures) {
                    result.message += " " + failed;
                }
            }
        }
        return result;
    }

    // 自動保存ファイルの反映（派生データのため失敗は警告に留める）。
    for (const PreparedAutosaveRewrite& rewrite : autosaveRewrites) {
        if (!WriteFileAtomically(rewrite.newFile, rewrite.newText)) {
            result.warnings.push_back("Autosave data for '" + rewrite.scenePath +
                                      "' could not be updated.");
            continue;
        }
        if (rewrite.newFile != rewrite.oldFile) {
            std::error_code error;
            fs::remove(rewrite.oldFile, error);
            if (error) {
                result.warnings.push_back("The old autosave file for '" + rewrite.scenePath +
                                          "' could not be removed.");
            }
        }
    }

    // ---- 成功 ----
    result.success = true;
    result.currentSceneMoved =
        !ctx.currentSceneRelative.empty() &&
        AssetPathMatchesMapping(mapping, ctx.currentSceneRelative);
    result.currentSceneFileRewritten = currentSceneRewritten;
    result.currentSceneDiskText = currentSceneNewText;
    for (const PreparedRewrite& rewrite : rewrites) {
        result.rewrittenReferenceCount += rewrite.referenceCount;
        if (rewrite.referenceCount > 0) {
            ++result.rewrittenFileCount;
            std::string remappedRelative = rewrite.relativePath;
            RemapAssetPath(mapping, remappedRelative);
            result.rewrittenFiles.push_back(remappedRelative);
        }
    }
    result.message = std::string(verbPast) + " '" + oldNormalized + "' to '" + newNormalized + "'.";
    if (result.rewrittenFileCount > 0) {
        result.message += " Updated " + std::to_string(result.rewrittenReferenceCount) +
                          " reference(s) in " + std::to_string(result.rewrittenFileCount) +
                          " file(s).";
    }
    if (result.scriptClassRenamed) {
        result.message +=
            " The script class was renamed to '" + FileStemOf(newNormalized) + "'.";
    }
    return result;
}

} // namespace assetops_detail

// ファイル/フォルダの名前を変更する。
inline AssetOperationResult ExecuteAssetRename(const AssetOperationContext& ctx,
                                               const std::string& targetRelative, bool isFolder,
                                               const std::string& newName) {
    std::string oldNormalized;
    if (!NormalizeProjectRelativePath(targetRelative, oldNormalized)) {
        AssetOperationResult result;
        result.message = "The path is outside the project folder.";
        return result;
    }
    // 区切り文字を含む名前をパスとして解釈しないよう、名前自体を先に検査する。
    std::string nameError;
    if (!ValidateAssetName(newName, nameError)) {
        AssetOperationResult result;
        result.message = nameError;
        return result;
    }
    const std::string parent = assetops_detail::ParentPathOf(oldNormalized);
    const std::string newRelative = parent.empty() ? newName : parent + "/" + newName;
    return assetops_detail::ExecuteRenameOrMove(ctx, oldNormalized, isFolder, newRelative,
                                                "Renamed");
}

// ファイル/フォルダを別フォルダへ移動する（名前は変えない）。
inline AssetOperationResult ExecuteAssetMove(const AssetOperationContext& ctx,
                                             const std::string& targetRelative, bool isFolder,
                                             const std::string& destinationFolderRelative) {
    std::string oldNormalized;
    std::string destNormalized;
    if (!NormalizeProjectRelativePath(targetRelative, oldNormalized) ||
        !NormalizeProjectRelativePath(destinationFolderRelative, destNormalized)) {
        AssetOperationResult result;
        result.message = "The path is outside the project folder.";
        return result;
    }
    const std::string newRelative =
        destNormalized + "/" + assetops_detail::FileNameOf(oldNormalized);
    return assetops_detail::ExecuteRenameOrMove(ctx, oldNormalized, isFolder, newRelative,
                                                "Moved");
}

// 削除前の確認情報（確認ダイアログの警告表示用）。
struct AssetDeleteInfo {
    bool canDelete = false;
    std::string blockReason; // 削除できない理由（英語）
    int fileCount = 0;       // 削除されるファイル数
    int referenceCount = 0;  // ファイル走査分の参照総数
    std::vector<std::string> referencingFiles;
    std::vector<std::string> unreadableFiles; // 読めず参照の有無が不明なファイル
    int currentSceneReferenceCount = 0;
    bool isStartScene = false;
    bool isCurrentScene = false;
};

namespace assetops_detail {

// 削除対象への参照を数える（ファイル走査分）。
// 現在のシーンファイルはメモリ上の集計と二重にならないよう除く
// （未保存変更を含むメモリ側で数える）。
inline void CountDeleteReferences(const AssetOperationContext& ctx,
                                  const AssetPathMapping& mapping, int& outCount,
                                  std::vector<std::string>& outReferencingFiles,
                                  std::vector<std::string>& outUnreadableFiles) {
    outCount = 0;
    const std::vector<AssetReferenceFileEntry> entries =
        CollectRewriteTargetFiles(ctx.baseDir, ctx.projectOpen, ctx.currentSceneRelative);
    for (const AssetReferenceFileEntry& entry : entries) {
        std::string currentNormalized;
        if (!ctx.currentSceneRelative.empty() &&
            NormalizeProjectRelativePath(ctx.currentSceneRelative, currentNormalized) &&
            IsSamePrefabPath(entry.relativePath, currentNormalized)) {
            continue;
        }
        std::string text;
        if (!ReadTextFile(entry.fullPath, text)) {
            outUnreadableFiles.push_back(entry.relativePath);
            continue;
        }
        int count = 0;
        if (!CountSceneJsonReferences(text, mapping, count)) {
            if (TextMayReferencePath(text, mapping)) {
                outUnreadableFiles.push_back(entry.relativePath);
            }
            continue;
        }
        if (count > 0) {
            outCount += count;
            outReferencingFiles.push_back(entry.relativePath);
        }
    }
    // マテリアルファイル内のテクスチャ参照も数える。
    for (const std::string& materialRelative : EnumerateMaterialFiles(ctx.baseDir)) {
        std::string text;
        if (!ReadTextFile(FullPathOf(ctx.baseDir, materialRelative), text)) {
            outUnreadableFiles.push_back(materialRelative);
            continue;
        }
        int count = 0;
        if (!CountMaterialJsonReferences(text, mapping, count)) {
            if (TextMayReferencePath(text, mapping)) {
                outUnreadableFiles.push_back(materialRelative);
            }
            continue;
        }
        if (count > 0) {
            outCount += count;
            outReferencingFiles.push_back(materialRelative);
        }
    }
}

// 削除の可否と保護条件を検査する（分析と実行で共通）。
inline bool CheckDeleteProtection(const AssetOperationContext& ctx,
                                  const AssetPathMapping& mapping, bool isFolder,
                                  std::string& outBlockReason, bool& outIsStartScene,
                                  bool& outIsCurrentScene) {
    outBlockReason.clear();
    outIsStartScene = false;
    outIsCurrentScene = false;
    if (!ctx.currentSceneRelative.empty() &&
        AssetPathMatchesMapping(mapping, ctx.currentSceneRelative)) {
        outIsCurrentScene = true;
        outBlockReason = isFolder
                             ? "The folder contains the currently open scene. Close the "
                               "scene (open another one) before deleting it."
                             : "The currently open scene cannot be deleted. Open another "
                               "scene first.";
        return false;
    }
    if (ctx.projectOpen) {
        Engine::ProjectSettings settings;
        if (!Engine::LoadProjectSettings(ctx.baseDir / "project.json", settings)) {
            outBlockReason = "project.json could not be read, so the start scene cannot "
                             "be verified. Deletion is canceled.";
            return false;
        }
        if (AssetPathMatchesMapping(mapping, settings.startScene)) {
            outIsStartScene = true;
            outBlockReason = "The start scene cannot be deleted. Change the start scene "
                             "in Project Settings first.";
            return false;
        }
    }
    return true;
}

} // namespace assetops_detail

// 削除前の確認情報を集める。
inline AssetDeleteInfo AnalyzeAssetDelete(const AssetOperationContext& ctx,
                                          const std::string& targetRelative, bool isFolder) {
    AssetDeleteInfo info;
    std::string oldNormalized;
    if (!NormalizeProjectRelativePath(targetRelative, oldNormalized)) {
        info.blockReason = "The path is outside the project folder.";
        return info;
    }
    AssetPathMapping mapping;
    mapping.oldPath = oldNormalized;
    mapping.isFolder = isFolder;
    mapping.isDelete = true;

    std::string scopeError;
    if (!assetops_detail::IsOperableAssetPath(oldNormalized, isFolder, scopeError)) {
        info.blockReason = scopeError;
        return info;
    }
    const std::filesystem::path oldFull = assetops_detail::FullPathOf(ctx.baseDir, oldNormalized);
    if (isFolder ? !assetops_detail::PathIsDirectory(oldFull)
                 : !assetops_detail::PathIsRegularFile(oldFull)) {
        info.blockReason = "'" + oldNormalized + "' no longer exists.";
        return info;
    }
    info.fileCount = isFolder
                         ? static_cast<int>(assetops_detail::ListFilesUnder(ctx.baseDir, oldNormalized).size())
                         : 1;
    if (!assetops_detail::CheckDeleteProtection(ctx, mapping, isFolder, info.blockReason,
                                                info.isStartScene, info.isCurrentScene)) {
        return info;
    }
    assetops_detail::CountDeleteReferences(ctx, mapping, info.referenceCount,
                                           info.referencingFiles, info.unreadableFiles);
    if (ctx.currentScene) {
        info.currentSceneReferenceCount = CountSceneAssetReferences(*ctx.currentScene, mapping);
    }
    info.canDelete = true;
    return info;
}

// ファイル/フォルダを削除する。参照は書き換えず、参照切れになる件数を報告する。
inline AssetOperationResult ExecuteAssetDelete(const AssetOperationContext& ctx,
                                               const std::string& targetRelative,
                                               bool isFolder) {
    namespace fs = std::filesystem;
    AssetOperationResult result;
    std::string oldNormalized;
    if (!NormalizeProjectRelativePath(targetRelative, oldNormalized)) {
        result.message = "The path is outside the project folder.";
        return result;
    }
    result.mapping.oldPath = oldNormalized;
    result.mapping.isFolder = isFolder;
    result.mapping.isDelete = true;
    const AssetPathMapping& mapping = result.mapping;

    std::string scopeError;
    if (!assetops_detail::IsOperableAssetPath(oldNormalized, isFolder, scopeError)) {
        result.message = scopeError;
        return result;
    }
    const fs::path oldFull = assetops_detail::FullPathOf(ctx.baseDir, oldNormalized);
    if (isFolder ? !assetops_detail::PathIsDirectory(oldFull)
                 : !assetops_detail::PathIsRegularFile(oldFull)) {
        result.message = "'" + oldNormalized + "' no longer exists.";
        return result;
    }
    std::string blockReason;
    bool isStartScene = false;
    bool isCurrentScene = false;
    if (!assetops_detail::CheckDeleteProtection(ctx, mapping, isFolder, blockReason,
                                                isStartScene, isCurrentScene)) {
        result.message = blockReason;
        return result;
    }

    result.affectedOldPaths =
        isFolder ? assetops_detail::ListFilesUnder(ctx.baseDir, oldNormalized)
                 : std::vector<std::string>{oldNormalized};

    // 参照切れになる件数を数える（報告用。削除自体は止めない）。
    int referenceCount = 0;
    std::vector<std::string> referencingFiles;
    std::vector<std::string> unreadableFiles;
    assetops_detail::CountDeleteReferences(ctx, mapping, referenceCount, referencingFiles,
                                           unreadableFiles);
    const int currentSceneReferences =
        ctx.currentScene ? CountSceneAssetReferences(*ctx.currentScene, mapping) : 0;
    for (const std::string& unreadable : unreadableFiles) {
        result.warnings.push_back("'" + unreadable +
                                  "' could not be read; it may still reference the asset.");
    }

    std::error_code error;
    if (isFolder) {
        fs::remove_all(oldFull, error);
    } else {
        fs::remove(oldFull, error);
    }
    if (assetops_detail::PathExists(oldFull)) {
        result.partialFailure = true;
        result.message = "Some files under '" + oldNormalized +
                         "' could not be deleted. They may be in use by another program.";
        return result;
    }
    if (error) {
        result.warnings.push_back("Deletion reported an error, but the item is gone.");
    }

    // インポート設定（.meta.json）も一緒に削除する
    // （フォルダ削除では配下のmetaが一緒に消える）。
    if (!isFolder) {
        const fs::path metaPath = assetops_detail::ImportMetaFullPath(oldFull);
        if (assetops_detail::PathExists(metaPath)) {
            std::error_code removeError;
            fs::remove(metaPath, removeError);
            if (removeError) {
                result.warnings.push_back(
                    "The import settings (.meta.json) could not be removed.");
            }
        }
    }

    // 削除されたシーンの自動保存ファイルも片付ける。
    {
        const fs::path autosaveDir = ctx.baseDir / L".mudx" / L"autosave";
        for (const fs::path& autosaveFile : ListAutosaveFiles(autosaveDir)) {
            std::string text;
            AutosaveMeta meta;
            std::string sceneJson;
            if (!assetops_detail::ReadTextFile(autosaveFile, text) ||
                !ParseAutosaveFile(text, meta, sceneJson)) {
                continue;
            }
            if (AssetPathMatchesMapping(mapping, meta.scenePath)) {
                std::error_code removeError;
                fs::remove(autosaveFile, removeError);
                if (removeError) {
                    result.warnings.push_back("Autosave data for '" + meta.scenePath +
                                              "' could not be removed.");
                }
            }
        }
        if (!isFolder) {
            std::error_code removeError;
            fs::remove(AutosaveFilePathFor(ctx.baseDir, oldNormalized), removeError);
            removeError.clear();
            fs::remove(LegacyAutosaveFilePathFor(ctx.baseDir, oldNormalized), removeError);
        }
    }

    result.success = true;
    result.message = "Deleted '" + oldNormalized + "'.";
    const int totalReferences = referenceCount + currentSceneReferences;
    if (totalReferences > 0) {
        const int fileCount = static_cast<int>(referencingFiles.size()) +
                              (currentSceneReferences > 0 ? 1 : 0);
        result.message += " " + std::to_string(totalReferences) + " reference(s) in " +
                          std::to_string(fileCount) +
                          " file(s) now point to a missing asset.";
    }
    if (currentSceneReferences > 0) {
        result.message +=
            " The current scene still references it; update or remove those references.";
    }
    return result;
}

// assets/ 配下に新しいフォルダを作成する（一意な既定名で作る）。
inline AssetOperationResult ExecuteCreateFolder(const AssetOperationContext& ctx,
                                                const std::string& parentRelative,
                                                std::string& outCreatedRelative) {
    namespace fs = std::filesystem;
    AssetOperationResult result;
    outCreatedRelative.clear();
    std::string parentNormalized;
    if (!NormalizeProjectRelativePath(parentRelative, parentNormalized)) {
        result.message = "The path is outside the project folder.";
        return result;
    }
    const std::vector<std::string> elements =
        assetops_detail::SplitCompareElements(parentNormalized);
    if (elements.empty() || elements.front() != "assets") {
        result.message = "Folders can only be created under assets/.";
        return result;
    }
    const fs::path parentFull = assetops_detail::FullPathOf(ctx.baseDir, parentNormalized);
    if (!assetops_detail::PathExists(parentFull)) {
        // assets/ 自体が無い場合は作る（最初のフォルダ作成用）。
        std::error_code error;
        fs::create_directories(parentFull, error);
        if (error || !assetops_detail::PathIsDirectory(parentFull)) {
            result.message = "The assets folder could not be created.";
            return result;
        }
    } else if (!assetops_detail::PathIsDirectory(parentFull)) {
        result.message = "The destination folder does not exist.";
        return result;
    }
    std::string name = "New Folder";
    for (int suffix = 1; assetops_detail::NameExistsInFolder(ctx.baseDir, parentNormalized, name, "");
         ++suffix) {
        name = "New Folder " + std::to_string(suffix);
    }
    std::error_code error;
    fs::create_directory(parentFull / fs::path(std::u8string(name.begin(), name.end())), error);
    if (error) {
        result.message = "The folder could not be created.";
        return result;
    }
    outCreatedRelative = parentNormalized + "/" + name;
    result.mapping.oldPath = outCreatedRelative;
    result.mapping.isFolder = true;
    result.success = true;
    result.message = "Created folder '" + outCreatedRelative + "'.";
    return result;
}

// ---- UI（改名・削除ダイアログと実行要求） ----

enum class AssetOperationKind {
    Rename,
    Move,
    Delete,
    CreateFolder,
};

// アセット操作UIの状態。ダイアログ描画と実行要求の受け渡しに使う。
// 実行自体は EditorScene が描画後に行う（描画中のファイル変更を避けるため）。
struct AssetOperationUiState {
    // 改名ダイアログ。
    bool renameRequested = false;
    bool renameFocusPending = false;
    std::string renameTarget; // 相対パス
    bool renameIsFolder = false;
    char renameBuffer[512] = {};
    // 削除ダイアログ。
    bool deleteRequested = false;
    std::string deleteTarget; // 相対パス
    bool deleteIsFolder = false;
    AssetDeleteInfo deleteInfo;
    // 実行要求（EditorScene が処理して executeRequested を下ろす）。
    bool executeRequested = false;
    AssetOperationKind executeKind = AssetOperationKind::Rename;
    std::string executeTarget;
    bool executeIsFolder = false;
    std::string executeArgument; // 改名: 新しい名前 / 移動: 移動先 / 作成: 親フォルダ
};

// 改名ダイアログを開く要求。
inline void RequestAssetRename(AssetOperationUiState& state, const std::string& targetRelative,
                               bool isFolder) {
    state.renameTarget = targetRelative;
    state.renameIsFolder = isFolder;
    const std::string name = assetops_detail::FileNameOf(targetRelative);
    std::snprintf(state.renameBuffer, sizeof(state.renameBuffer), "%s", name.c_str());
    state.renameRequested = true;
    state.renameFocusPending = true;
}

// 削除確認ダイアログを開く要求（参照警告の集計もここで行う）。
inline void RequestAssetDelete(AssetOperationUiState& state, const AssetOperationContext& ctx,
                               const std::string& targetRelative, bool isFolder) {
    state.deleteTarget = targetRelative;
    state.deleteIsFolder = isFolder;
    state.deleteInfo = AnalyzeAssetDelete(ctx, targetRelative, isFolder);
    state.deleteRequested = true;
}

// 移動の実行要求。同じフォルダへの移動と、フォルダ自身/配下への移動は
// ドラッグ＆ドロップの誤操作として静かに無視する。
inline void RequestAssetMove(AssetOperationUiState& state, const std::string& targetRelative,
                             bool isFolder, const std::string& destinationFolderRelative) {
    std::string oldNormalized;
    std::string destNormalized;
    if (!NormalizeProjectRelativePath(targetRelative, oldNormalized) ||
        !NormalizeProjectRelativePath(destinationFolderRelative, destNormalized)) {
        return;
    }
    if (IsSamePrefabPath(assetops_detail::ParentPathOf(oldNormalized), destNormalized)) {
        return; // 既にそのフォルダにある
    }
    if (isFolder) {
        const std::vector<std::string> oldElements =
            assetops_detail::SplitCompareElements(oldNormalized);
        const std::vector<std::string> destElements =
            assetops_detail::SplitCompareElements(destNormalized);
        if (assetops_detail::ElementsHavePrefix(destElements, oldElements)) {
            return; // 自分自身または配下
        }
    }
    state.executeKind = AssetOperationKind::Move;
    state.executeTarget = oldNormalized;
    state.executeIsFolder = isFolder;
    state.executeArgument = destNormalized;
    state.executeRequested = true;
}

// フォルダ作成の実行要求。
inline void RequestCreateFolder(AssetOperationUiState& state,
                                const std::string& parentFolderRelative) {
    state.executeKind = AssetOperationKind::CreateFolder;
    state.executeTarget.clear();
    state.executeIsFolder = true;
    state.executeArgument = parentFolderRelative;
    state.executeRequested = true;
}

// ダイアログのレイアウト（実ImGuiハーネスでクリック位置を取るため）。
struct AssetOperationDialogLayout {
    bool renameVisible = false;
    bool deleteVisible = false;
    ImVec2 renameInputMin{};
    ImVec2 renameInputMax{};
    ImVec2 renameConfirmMin{};
    ImVec2 renameConfirmMax{};
    ImVec2 renameCancelMin{};
    ImVec2 renameCancelMax{};
    ImVec2 deleteConfirmMin{};
    ImVec2 deleteConfirmMax{};
    ImVec2 deleteCancelMin{};
    ImVec2 deleteCancelMax{};
};

// 改名・削除ダイアログを描く。enabled が false（Play中）の場合は
// 確定ボタンを無効化する。確定時は state へ実行要求を入れる。
inline AssetOperationDialogLayout DrawAssetOperationDialogs(AssetOperationUiState& state,
                                                            bool enabled) {
    AssetOperationDialogLayout layout;

    // ---- 改名ダイアログ ----
    if (state.renameRequested) {
        ImGui::OpenPopup("AssetRename");
        state.renameRequested = false;
    }
    if (ImGui::BeginPopupModal("AssetRename", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        layout.renameVisible = true;
        const std::string oldName = assetops_detail::FileNameOf(state.renameTarget);
        ImGui::Text("Rename '%s'", oldName.c_str());
        ImGui::TextDisabled("%s", state.renameTarget.c_str());
        if (state.renameFocusPending) {
            ImGui::SetKeyboardFocusHere();
            state.renameFocusPending = false;
        }
        ImGui::SetNextItemWidth(360.0f);
        const bool entered = ImGui::InputText("##AssetRenameName", state.renameBuffer,
                                              sizeof(state.renameBuffer),
                                              ImGuiInputTextFlags_EnterReturnsTrue |
                                                  ImGuiInputTextFlags_AutoSelectAll);
        layout.renameInputMin = ImGui::GetItemRectMin();
        layout.renameInputMax = ImGui::GetItemRectMax();
        const std::string newName = state.renameBuffer;
        const bool unchanged = newName == oldName;
        std::string nameError;
        const bool nameOk =
            !unchanged &&
            (state.renameIsFolder
                 ? ValidateAssetName(newName, nameError)
                 : ValidateRenamedFileName(state.renameTarget, newName, nameError));
        if (unchanged) {
            ImGui::TextDisabled("Enter a different name.");
        } else if (!nameOk) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", nameError.c_str());
        } else {
            ImGui::TextDisabled("References in scenes, prefabs, and project settings "
                                "will be updated.");
        }
        if (!enabled) {
            ImGui::TextDisabled("Asset operations are not available during Play.");
        }
        const auto confirmRename = [&state, &newName]() {
            state.executeKind = AssetOperationKind::Rename;
            state.executeTarget = state.renameTarget;
            state.executeIsFolder = state.renameIsFolder;
            state.executeArgument = newName;
            state.executeRequested = true;
            ImGui::CloseCurrentPopup();
        };
        if (entered && nameOk && enabled) {
            confirmRename();
        }
        ImGui::BeginDisabled(!nameOk || !enabled);
        if (ImGui::Button("Rename", {120.0f, 0.0f})) {
            confirmRename();
        }
        layout.renameConfirmMin = ImGui::GetItemRectMin();
        layout.renameConfirmMax = ImGui::GetItemRectMax();
        ItemTip(kTipAssetRenameConfirm);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel", {120.0f, 0.0f})) {
            ImGui::CloseCurrentPopup();
        }
        layout.renameCancelMin = ImGui::GetItemRectMin();
        layout.renameCancelMax = ImGui::GetItemRectMax();
        ItemTip(kTipDialogCancel);
        ImGui::EndPopup();
    }

    // ---- 削除確認ダイアログ ----
    if (state.deleteRequested) {
        ImGui::OpenPopup("AssetDelete");
        state.deleteRequested = false;
    }
    if (ImGui::BeginPopupModal("AssetDelete", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        layout.deleteVisible = true;
        const AssetDeleteInfo& info = state.deleteInfo;
        const std::string name = assetops_detail::FileNameOf(state.deleteTarget);
        if (state.deleteIsFolder) {
            ImGui::Text("Delete folder '%s'?", name.c_str());
        } else {
            ImGui::Text("Delete '%s'?", name.c_str());
        }
        ImGui::TextDisabled("%s", state.deleteTarget.c_str());
        if (state.deleteIsFolder) {
            ImGui::Text("The folder contains %d file(s). All of them will be deleted.",
                        info.fileCount);
        }
        ImGui::Separator();
        if (!info.canDelete) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s",
                               info.blockReason.c_str());
        } else if (info.referenceCount > 0 || info.currentSceneReferenceCount > 0) {
            const int total = info.referenceCount + info.currentSceneReferenceCount;
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.4f, 1.0f),
                               "This asset is referenced in %d place(s):", total);
            constexpr std::size_t kMaxListedFiles = 5;
            const std::size_t listed =
                std::min(info.referencingFiles.size(), kMaxListedFiles);
            for (std::size_t i = 0; i < listed; ++i) {
                ImGui::TextDisabled("  - %s", info.referencingFiles[i].c_str());
            }
            if (info.referencingFiles.size() > listed) {
                ImGui::TextDisabled("  - and %d more file(s).",
                                    static_cast<int>(info.referencingFiles.size() - listed));
            }
            if (info.currentSceneReferenceCount > 0) {
                ImGui::TextDisabled("  - the current scene (%d reference(s))",
                                    info.currentSceneReferenceCount);
            }
            ImGui::Text("References will point to a missing asset after deletion.");
        } else {
            ImGui::Text("It is not referenced by any scene or prefab.");
        }
        if (!info.unreadableFiles.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.4f, 1.0f),
                               "These files could not be read and may reference it:");
            for (const std::string& unreadable : info.unreadableFiles) {
                ImGui::TextDisabled("  - %s", unreadable.c_str());
            }
        }
        if (!enabled) {
            ImGui::TextDisabled("Asset operations are not available during Play.");
        }
        ImGui::BeginDisabled(!info.canDelete || !enabled);
        if (ImGui::Button("Delete", {120.0f, 0.0f})) {
            state.executeKind = AssetOperationKind::Delete;
            state.executeTarget = state.deleteTarget;
            state.executeIsFolder = state.deleteIsFolder;
            state.executeArgument.clear();
            state.executeRequested = true;
            ImGui::CloseCurrentPopup();
        }
        layout.deleteConfirmMin = ImGui::GetItemRectMin();
        layout.deleteConfirmMax = ImGui::GetItemRectMax();
        ItemTip(kTipAssetDeleteConfirm);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel", {120.0f, 0.0f})) {
            ImGui::CloseCurrentPopup();
        }
        layout.deleteCancelMin = ImGui::GetItemRectMin();
        layout.deleteCancelMax = ImGui::GetItemRectMax();
        ItemTip(kTipDialogCancel);
        ImGui::EndPopup();
    }

    return layout;
}

} // namespace MuDX::Editor
