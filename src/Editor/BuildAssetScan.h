#pragma once

// Build Game のアセット収集補助: C#スクリプトの文字列リテラルから
// プロジェクト相対のアセットパスらしいものを拾う。
//
// シーンのコンポーネントが参照するアセット（モデル・音声ソース等）は
// BuildGame がシーンから集めるが、Audio.Play("assets/collect.wav") のように
// スクリプト内だけで参照されるアセットはシーンに現れないため、そのままでは
// ビルド出力から漏れてしまう。ここではスクリプト本文を走査して候補を返す。
// 実在しない候補はコピー段階で失敗として数えられ、ビルド結果に表示される。

#include <cctype>
#include <string>
#include <vector>

namespace MuDX::Editor {

// 候補とみなす拡張子（小文字）。スクリプトが読み込みうる形式に限る。
inline bool IsScriptAssetExtension(const std::string& extension) {
    static const char* kExtensions[] = {
        ".wav", ".mp3", ".ogg", ".png", ".jpg", ".jpeg", ".bmp", ".gif",
        ".fbx", ".obj", ".ttf", ".otf", ".json", ".txt",
    };
    for (const char* candidate : kExtensions) {
        if (extension == candidate) {
            return true;
        }
    }
    return false;
}

// 文字列リテラル1つがプロジェクト相対アセットパスらしいかを判定し、
// 正規化したパス（区切りは '/'）を返す。らしくなければ空文字列。
inline std::string NormalizeScriptAssetPath(const std::string& literal) {
    std::string path = literal;
    for (char& ch : path) {
        if (ch == '\\') {
            ch = '/';
        }
    }
    // 絶対パス・URL・親フォルダ参照・空白や書式指定を含むものは対象外。
    if (path.empty() || path.front() == '/' || path.find("://") != std::string::npos ||
        path.find("..") != std::string::npos) {
        return {};
    }
    for (const char ch : path) {
        const bool allowed = std::isalnum(static_cast<unsigned char>(ch)) || ch == '/' ||
                             ch == '.' || ch == '_' || ch == '-' || ch == '+';
        if (!allowed) {
            return {};
        }
    }
    // プロジェクト相対パスはフォルダ区切りを含む（"collect.wav" のような
    // フォルダなしの名前はプロジェクト基準の解決先が定まらないため対象外）。
    if (path.find('/') == std::string::npos) {
        return {};
    }
    const std::size_t dot = path.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= path.size()) {
        return {};
    }
    std::string extension = path.substr(dot);
    for (char& ch : extension) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    if (!IsScriptAssetExtension(extension)) {
        return {};
    }
    return path;
}

// スクリプト本文からアセットパス候補を重複なしで集める。
// 二重引用符の文字列リテラルだけを見る（エスケープ \" に対応）。
inline std::vector<std::string> ScanScriptTextForAssetPaths(const std::string& scriptText) {
    std::vector<std::string> results;
    std::size_t i = 0;
    while (i < scriptText.size()) {
        if (scriptText[i] != '"') {
            ++i;
            continue;
        }
        // 文字列リテラルの終端を探す（\" と \\ のエスケープを読み飛ばす）。
        std::string literal;
        std::size_t j = i + 1;
        bool closed = false;
        while (j < scriptText.size()) {
            const char ch = scriptText[j];
            if (ch == '\\' && j + 1 < scriptText.size()) {
                literal += scriptText[j + 1];
                j += 2;
                continue;
            }
            if (ch == '"') {
                closed = true;
                break;
            }
            if (ch == '\n') {
                break; // 通常文字列は行を跨がない
            }
            literal += ch;
            ++j;
        }
        if (!closed) {
            break;
        }
        const std::string normalized = NormalizeScriptAssetPath(literal);
        if (!normalized.empty()) {
            bool duplicate = false;
            for (const std::string& existing : results) {
                if (existing == normalized) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) {
                results.push_back(normalized);
            }
        }
        i = j + 1;
    }
    return results;
}

} // namespace MuDX::Editor
