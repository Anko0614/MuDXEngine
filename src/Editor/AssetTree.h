#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace MuDX::Editor {

// アセットの種類（拡張子で判定する）。Projectパネルの色分け表示と
// ドロップ可否判定で共通に使う。
enum class AssetKind {
    Model,   // 3Dモデル（.obj / .fbx）
    Texture, // 画像（.png / .jpg / .jpeg / .bmp）
    Script,  // C#スクリプト（.cs）
    Audio,   // 音声（.wav / .mp3 / .ogg）
    Font,    // フォント（.ttf / .ttc / .otf）
    Prefab,  // プレハブ（.prefab.json）
    Material, // マテリアル（.material.json）
    Scene,   // シーン（.json）
    Other,   // その他
};

inline std::string AssetPathToLowerAscii(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

inline bool AssetPathHasExtension(const std::string& path, const char* extension) {
    const std::string lower = AssetPathToLowerAscii(path);
    const std::string ext = extension;
    return lower.size() >= ext.size() &&
           lower.compare(lower.size() - ext.size(), ext.size(), ext) == 0;
}

// パスがインポート設定ファイル（.meta.json）か。
// 一覧表示やシーン判定から除外するために使う。
inline bool IsImportMetaAssetPath(const std::string& path) {
    return AssetPathHasExtension(path, ".meta.json");
}

// パスの拡張子からアセットの種類を判定する（大文字小文字を区別しない）。
inline AssetKind ClassifyAssetPath(const std::string& path) {
    // インポート設定は通常アセットとして表示しない（.json のシーン判定より先）。
    if (IsImportMetaAssetPath(path)) {
        return AssetKind::Other;
    }
    if (AssetPathHasExtension(path, ".obj") || AssetPathHasExtension(path, ".fbx")) {
        return AssetKind::Model;
    }
    if (AssetPathHasExtension(path, ".png") || AssetPathHasExtension(path, ".jpg") ||
        AssetPathHasExtension(path, ".jpeg") || AssetPathHasExtension(path, ".bmp")) {
        return AssetKind::Texture;
    }
    if (AssetPathHasExtension(path, ".cs")) {
        return AssetKind::Script;
    }
    if (AssetPathHasExtension(path, ".wav") || AssetPathHasExtension(path, ".mp3") ||
        AssetPathHasExtension(path, ".ogg")) {
        return AssetKind::Audio;
    }
    if (AssetPathHasExtension(path, ".ttf") || AssetPathHasExtension(path, ".ttc") ||
        AssetPathHasExtension(path, ".otf")) {
        return AssetKind::Font;
    }
    // プレハブは .prefab.json のため、シーン判定より先に見る。
    if (AssetPathHasExtension(path, ".prefab.json")) {
        return AssetKind::Prefab;
    }
    // マテリアルも .material.json のため、シーン判定より先に見る。
    if (AssetPathHasExtension(path, ".material.json")) {
        return AssetKind::Material;
    }
    if (AssetPathHasExtension(path, ".json")) {
        return AssetKind::Scene;
    }
    return AssetKind::Other;
}

// 一覧で名前の前に付ける短いラベル。
inline const char* AssetKindLabel(AssetKind kind) {
    switch (kind) {
    case AssetKind::Model: return "[3D]";
    case AssetKind::Texture: return "[IMG]";
    case AssetKind::Script: return "[CS]";
    case AssetKind::Audio: return "[SND]";
    case AssetKind::Font: return "[FONT]";
    case AssetKind::Prefab: return "[PREFAB]";
    case AssetKind::Material: return "[MAT]";
    case AssetKind::Scene: return "[SCENE]";
    case AssetKind::Other: return "[FILE]";
    }
    return "[FILE]";
}

// ツールチップ等で使う種類の名前。
inline const char* AssetKindName(AssetKind kind) {
    switch (kind) {
    case AssetKind::Model: return "3D Model";
    case AssetKind::Texture: return "Texture";
    case AssetKind::Script: return "Script";
    case AssetKind::Audio: return "Audio";
    case AssetKind::Font: return "Font";
    case AssetKind::Prefab: return "Prefab";
    case AssetKind::Material: return "Material";
    case AssetKind::Scene: return "Scene";
    case AssetKind::Other: return "File";
    }
    return "File";
}

// 自然順比較。大文字小文字を区別せず、数字の並びは数値として比較する
// （例: file2 < file10）。戻り値は負（aが先）/ 0（等しい）/ 正（bが先）。
inline int CompareAssetNames(const std::string& a, const std::string& b) {
    const auto lowerChar = [](char c) {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    const auto isDigit = [](char c) { return c >= '0' && c <= '9'; };

    std::size_t i = 0;
    std::size_t j = 0;
    while (i < a.size() && j < b.size()) {
        if (isDigit(a[i]) && isDigit(b[j])) {
            // 数字列同士は数値として比べる（先行ゼロは読み飛ばす）。
            std::size_t iEnd = i;
            std::size_t jEnd = j;
            while (iEnd < a.size() && isDigit(a[iEnd])) {
                ++iEnd;
            }
            while (jEnd < b.size() && isDigit(b[jEnd])) {
                ++jEnd;
            }
            std::size_t iNum = i;
            std::size_t jNum = j;
            while (iNum + 1 < iEnd && a[iNum] == '0') {
                ++iNum;
            }
            while (jNum + 1 < jEnd && b[jNum] == '0') {
                ++jNum;
            }
            const std::size_t iLen = iEnd - iNum;
            const std::size_t jLen = jEnd - jNum;
            if (iLen != jLen) {
                return iLen < jLen ? -1 : 1;
            }
            for (std::size_t k = 0; k < iLen; ++k) {
                if (a[iNum + k] != b[jNum + k]) {
                    return a[iNum + k] < b[jNum + k] ? -1 : 1;
                }
            }
            i = iEnd;
            j = jEnd;
            continue;
        }
        const char ca = lowerChar(a[i]);
        const char cb = lowerChar(b[j]);
        if (ca != cb) {
            return ca < cb ? -1 : 1;
        }
        ++i;
        ++j;
    }
    if (i < a.size()) {
        return 1;
    }
    if (j < b.size()) {
        return -1;
    }
    // 大文字小文字だけ違う等、自然順で等しい場合は元の文字列で決定的に並べる。
    if (a == b) {
        return 0;
    }
    return a < b ? -1 : 1;
}

inline bool AssetNameLess(const std::string& a, const std::string& b) {
    return CompareAssetNames(a, b) < 0;
}

// アセットツリーのノード。path はプロジェクト基準の相対パス（'/'区切り）。
struct AssetTreeNode {
    std::string name; // 表示名（フォルダ名またはファイル名）
    std::string path; // 相対パス（フォルダは末尾の'/'なし）
    bool isFolder = false;
    AssetKind kind = AssetKind::Other; // ファイルのみ有効
    std::vector<AssetTreeNode> children;
};

// 子ノードを「フォルダ優先＋名前の自然順」に並べ替える（再帰）。
inline void SortAssetTree(AssetTreeNode& node) {
    std::sort(node.children.begin(), node.children.end(),
              [](const AssetTreeNode& a, const AssetTreeNode& b) {
                  if (a.isFolder != b.isFolder) {
                      return a.isFolder;
                  }
                  return CompareAssetNames(a.name, b.name) < 0;
              });
    for (AssetTreeNode& child : node.children) {
        SortAssetTree(child);
    }
}

// 相対パス一覧からフォルダツリーを構築する。
// ルートは表示しない仮想フォルダで、その子が最上位のフォルダ/ファイルになる。
// 区切りは '/' と '\\' の両方を受け付け、重複パスは1件にまとめる。
// 末尾が区切り文字のパスはフォルダとして扱う（空フォルダの表示用）。
inline AssetTreeNode BuildAssetTree(const std::vector<std::string>& relativePaths) {
    AssetTreeNode root;
    root.isFolder = true;

    for (const std::string& relativePath : relativePaths) {
        const bool explicitFolder =
            !relativePath.empty() &&
            (relativePath.back() == '/' || relativePath.back() == '\\');
        // パスを要素に分解する（空要素と "." は読み飛ばす）。
        std::vector<std::string> parts;
        std::string current;
        for (char c : relativePath) {
            if (c == '/' || c == '\\') {
                if (!current.empty() && current != ".") {
                    parts.push_back(current);
                }
                current.clear();
            } else {
                current.push_back(c);
            }
        }
        if (!current.empty() && current != ".") {
            parts.push_back(current);
        }
        if (parts.empty()) {
            continue;
        }

        AssetTreeNode* node = &root;
        std::string accumulated;
        for (std::size_t depth = 0; depth < parts.size(); ++depth) {
            const bool last = depth + 1 == parts.size();
            if (!accumulated.empty()) {
                accumulated.push_back('/');
            }
            accumulated += parts[depth];

            AssetTreeNode* found = nullptr;
            for (AssetTreeNode& child : node->children) {
                if (child.name == parts[depth]) {
                    found = &child;
                    break;
                }
            }
            if (!found) {
                AssetTreeNode created;
                created.name = parts[depth];
                created.path = accumulated;
                created.isFolder = !last || explicitFolder;
                created.kind = created.isFolder ? AssetKind::Other
                                                : ClassifyAssetPath(accumulated);
                node->children.push_back(std::move(created));
                found = &node->children.back();
            } else if ((!last || explicitFolder) && !found->isFolder) {
                // 同名ファイルがあった場所にフォルダが必要になった場合はフォルダ化する。
                found->isFolder = true;
                found->kind = AssetKind::Other;
            }
            node = found;
        }
    }

    SortAssetTree(root);
    return root;
}

// 検索フィルタへの一致判定。パス全体への部分一致で、大文字小文字を区別しない
// （ファイル名でもフォルダ名でも絞り込める）。空フィルタは常に一致する。
inline bool MatchesAssetFilter(const std::string& relativePath, const std::string& filter) {
    if (filter.empty()) {
        return true;
    }
    const std::string lowerPath = AssetPathToLowerAscii(relativePath);
    const std::string lowerFilter = AssetPathToLowerAscii(filter);
    return lowerPath.find(lowerFilter) != std::string::npos;
}

// フィルタで枝刈りしたツリーを返す。一致するファイルと、
// それを含むフォルダだけが残る。空フィルタでは元のツリーをそのまま返す。
inline AssetTreeNode FilterAssetTree(const AssetTreeNode& tree, const std::string& filter) {
    if (filter.empty()) {
        return tree;
    }
    AssetTreeNode result;
    result.name = tree.name;
    result.path = tree.path;
    result.isFolder = tree.isFolder;
    result.kind = tree.kind;
    for (const AssetTreeNode& child : tree.children) {
        if (child.isFolder) {
            AssetTreeNode filtered = FilterAssetTree(child, filter);
            // フォルダ名自体が一致する場合は空フォルダでも残す。
            if (!filtered.children.empty() || MatchesAssetFilter(child.path, filter)) {
                result.children.push_back(std::move(filtered));
            }
        } else if (MatchesAssetFilter(child.path, filter)) {
            result.children.push_back(child);
        }
    }
    return result;
}

// 表示順（深さ優先）でファイルのパス一覧を集める。
inline void CollectAssetFilePaths(const AssetTreeNode& node, std::vector<std::string>& out) {
    for (const AssetTreeNode& child : node.children) {
        if (child.isFolder) {
            CollectAssetFilePaths(child, out);
        } else {
            out.push_back(child.path);
        }
    }
}

// プレハブパスの比較用正規化。区切りを '/' に統一し、大文字小文字を
// 区別せず、'.' と '..' の要素を字句的に畳む（Scene側の循環検出と同じ
// 比較意味論に、要素の畳み込みを加えたもの）。
inline std::string NormalizePrefabPathForCompare(const std::string& path) {
    std::vector<std::string> parts;
    std::string current;
    const auto flush = [&parts, &current]() {
        if (current == "..") {
            if (!parts.empty() && parts.back() != "..") {
                parts.pop_back();
            } else {
                parts.push_back(current);
            }
        } else if (!current.empty() && current != ".") {
            parts.push_back(AssetPathToLowerAscii(current));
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
    std::string result;
    for (const std::string& part : parts) {
        if (!result.empty()) {
            result.push_back('/');
        }
        result += part;
    }
    return result;
}

// 2つのプレハブパスが同じファイルを指すか（大文字小文字・区切り・
// '.'/'..' 要素の違いを吸収して比較する）。
inline bool IsSamePrefabPath(const std::string& a, const std::string& b) {
    return NormalizePrefabPathForCompare(a) == NormalizePrefabPathForCompare(b);
}

// プロジェクト基準の相対パスとして安全か検査し、正規化した形を返す。
// 絶対パス（先頭の区切り・ドライブ指定）と、'..' でプロジェクト外へ
// 出るパスを拒否する。'..data' のような名前の要素は通常の名前として扱う。
inline bool NormalizeProjectRelativePath(const std::string& path, std::string& outNormalized) {
    if (path.empty()) {
        return false;
    }
    if (path.front() == '/' || path.front() == '\\') {
        return false; // 絶対パス
    }
    if (path.size() >= 2 && path[1] == ':' &&
        ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'))) {
        return false; // ドライブ指定付きパス
    }
    std::vector<std::string> parts;
    std::string current;
    const auto flush = [&parts, &current]() {
        if (current == "..") {
            if (!parts.empty()) {
                parts.pop_back();
            } else {
                parts.push_back(current); // 外へ出る印として残し、後で拒否する
            }
        } else if (!current.empty() && current != ".") {
            parts.push_back(current);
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
    if (parts.empty() || parts.front() == "..") {
        return false;
    }
    std::string result;
    for (const std::string& part : parts) {
        if (!result.empty()) {
            result.push_back('/');
        }
        result += part;
    }
    outNormalized = result;
    return true;
}

// 正規化済み相対パスが assets/ 配下にあるか（先頭要素で判定する）。
inline bool IsUnderAssetsDirectory(const std::string& normalizedRelativePath) {
    const std::size_t separator = normalizedRelativePath.find('/');
    const std::string first = separator == std::string::npos
                                  ? normalizedRelativePath
                                  : normalizedRelativePath.substr(0, separator);
    return AssetPathToLowerAscii(first) == "assets" && separator != std::string::npos;
}

// Viewportドロップ位置の計算。レイが当たればその点、y=0 平面と交われば
// その点、どちらも無い場合は fallbackDistance 先の点に置く（カメラ位置には
// 置かない）。fallbackDistance はレイ原点から注視点深度までの距離を渡す
// （平行投影では原点がカメラの1000後方にあるため、固定距離では後方へ落ちる）。
// 2D表示ではレイ原点（マウス位置）がそのまま配置位置になる。
struct DropPosition {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline DropPosition ComputeViewportDropPosition(DropPosition origin, DropPosition rayDirection,
                                                bool raycastHit, DropPosition hitPoint,
                                                bool is2D, float fallbackDistance) {
    if (raycastHit) {
        return hitPoint;
    }
    if (is2D) {
        return origin;
    }
    if (rayDirection.y < -1e-6f || rayDirection.y > 1e-6f) {
        const float t = -origin.y / rayDirection.y;
        if (t > 0.0f) {
            return {origin.x + rayDirection.x * t, 0.0f, origin.z + rayDirection.z * t};
        }
    }
    // 平面と交わらない（水平レイ等）場合は注視点深度の点に置く。
    const float distance = fallbackDistance > 0.0f ? fallbackDistance : 5.0f;
    DropPosition result{origin.x + rayDirection.x * distance,
                        origin.y + rayDirection.y * distance,
                        origin.z + rayDirection.z * distance};
    if (result.y < 0.0f) {
        result.y = 0.0f;
    }
    return result;
}

// グリッド表示の1節（フォルダ見出し＋その直下のファイル）。
// folder は見出しの操作対象フォルダで、仮想ルート直下の節では nullptr。
struct AssetGridSection {
    std::string folderPath; // 見出しに表示するパス（仮想ルート直下は "assets"）
    const AssetTreeNode* folder = nullptr;
    std::vector<const AssetTreeNode*> files;
};

// グリッド表示用に、フォルダごとの節を表示順で集める。
// 各フォルダの節は「そのフォルダ直下のファイル」だけを持ち、
// サブフォルダの節が後に続く。空フォルダも節として残る。
// （フォルダ優先のツリー順のまま再帰描画すると、親フォルダ直下の
// ファイルが最後のサブフォルダ見出しの下に出てしまうため、節で分ける。）
inline void CollectAssetGridSections(const AssetTreeNode& node,
                                     std::vector<AssetGridSection>& out) {
    AssetGridSection section;
    section.folderPath = node.path.empty() ? "assets" : node.path;
    section.folder = node.path.empty() ? nullptr : &node;
    for (const AssetTreeNode& child : node.children) {
        if (!child.isFolder) {
            section.files.push_back(&child);
        }
    }
    // 仮想ルートは直下ファイルがある場合だけ節にする。
    // 実フォルダは空でも見出し（ドロップ先・右クリック先）を残す。
    if (node.path.empty()) {
        if (!section.files.empty()) {
            out.push_back(std::move(section));
        }
    } else {
        out.push_back(std::move(section));
    }
    for (const AssetTreeNode& child : node.children) {
        if (child.isFolder) {
            CollectAssetGridSections(child, out);
        }
    }
}

// フォルダパスでツリー内のフォルダノードを探す（大文字小文字・区切りの
// 違いを吸収する）。見つからなければ nullptr。
inline const AssetTreeNode* FindAssetFolderNode(const AssetTreeNode& tree,
                                                const std::string& folderPath) {
    for (const AssetTreeNode& child : tree.children) {
        if (!child.isFolder) {
            continue;
        }
        if (IsSamePrefabPath(child.path, folderPath)) {
            return &child;
        }
        if (const AssetTreeNode* found = FindAssetFolderNode(child, folderPath)) {
            return found;
        }
    }
    return nullptr;
}

// グリッド表示の現在フォルダを、実在するフォルダへ解決する。
// 消えた・改名されたフォルダは存在する上位フォルダへ戻し、
// 最終的には assets ルートにする（壊れた表示にしないため）。
// assets ルート自体は、ツリーにノードが無くても（空の assets フォルダ）
// 有効な現在フォルダとして扱う。
inline std::string ResolveAssetGridFolder(const AssetTreeNode& tree,
                                          const std::string& folderPath) {
    std::string current;
    if (!NormalizeProjectRelativePath(folderPath, current)) {
        return "assets";
    }
    while (true) {
        if (IsSamePrefabPath(current, "assets")) {
            return "assets";
        }
        if (const AssetTreeNode* node = FindAssetFolderNode(tree, current)) {
            return node->path; // 実在する表記へ寄せる
        }
        const std::size_t separator = current.find_last_of('/');
        if (separator == std::string::npos) {
            return "assets";
        }
        current = current.substr(0, separator);
    }
}

// フォルダ1件分の中身（フォルダ優先の表示順）。
struct AssetFolderEntries {
    std::vector<const AssetTreeNode*> folders;
    std::vector<const AssetTreeNode*> files;
};

// 指定フォルダ直下のフォルダとファイルを集める（ツリーの表示順を保つ）。
inline AssetFolderEntries CollectAssetFolderEntries(const AssetTreeNode& tree,
                                                    const std::string& folderPath) {
    AssetFolderEntries entries;
    const AssetTreeNode* folder = FindAssetFolderNode(tree, folderPath);
    if (folder == nullptr) {
        return entries;
    }
    for (const AssetTreeNode& child : folder->children) {
        if (child.isFolder) {
            entries.folders.push_back(&child);
        } else {
            entries.files.push_back(&child);
        }
    }
    return entries;
}

// 検索中の一覧を集める（現在のフォルダに限らずツリー全体から）。
// フォルダは自身のパスが一致するものだけを含み（assets ルートは除く）、
// ファイルはパスが一致するものを含む。
inline void CollectAssetSearchEntriesRecursive(const AssetTreeNode& node,
                                               const std::string& filter,
                                               AssetFolderEntries& entries) {
    for (const AssetTreeNode& child : node.children) {
        if (child.isFolder) {
            if (!IsSamePrefabPath(child.path, "assets") &&
                MatchesAssetFilter(child.path, filter)) {
                entries.folders.push_back(&child);
            }
            CollectAssetSearchEntriesRecursive(child, filter, entries);
        } else if (MatchesAssetFilter(child.path, filter)) {
            entries.files.push_back(&child);
        }
    }
}

inline AssetFolderEntries CollectAssetSearchEntries(const AssetTreeNode& tree,
                                                    const std::string& filter) {
    AssetFolderEntries entries;
    if (!filter.empty()) {
        CollectAssetSearchEntriesRecursive(tree, filter, entries);
    }
    return entries;
}

// パンくずの1区間（表示名と、そのフォルダのパス）。
struct AssetBreadcrumbSegment {
    std::string name;
    std::string path;
};

// フォルダパスからパンくずの区間を作る（assets > models > ...）。
inline std::vector<AssetBreadcrumbSegment> AssetBreadcrumbSegments(
    const std::string& folderPath) {
    std::string normalized;
    if (!NormalizeProjectRelativePath(folderPath, normalized)) {
        normalized = "assets";
    }
    std::vector<AssetBreadcrumbSegment> segments;
    std::string accumulated;
    std::size_t start = 0;
    while (start <= normalized.size()) {
        const std::size_t separator = normalized.find('/', start);
        const std::string part = normalized.substr(
            start, separator == std::string::npos ? std::string::npos : separator - start);
        if (!part.empty()) {
            if (!accumulated.empty()) {
                accumulated.push_back('/');
            }
            accumulated += part;
            segments.push_back({part, accumulated});
        }
        if (separator == std::string::npos) {
            break;
        }
        start = separator + 1;
    }
    if (segments.empty()) {
        segments.push_back({"assets", "assets"});
    }
    return segments;
}

// ツリー内のファイル数を数える。
inline std::size_t CountAssetFiles(const AssetTreeNode& node) {
    std::size_t count = 0;
    for (const AssetTreeNode& child : node.children) {
        count += child.isFolder ? CountAssetFiles(child) : 1;
    }
    return count;
}

} // namespace MuDX::Editor
