#pragma once

#include <cctype>
#include <filesystem>
#include <string>
#include <system_error>

namespace MuDX::Core {

// アセットパス変換の例外安全なヘルパー。
// std::filesystem の変換（wstring() 等）や例外版 exists() は、
// 不正なUTF-8・長すぎるパス・変換できない文字で filesystem_error を
// 投げることがある。描画経路で例外が漏れると terminate→abort になるため、
// ここでは例外を捕捉して空文字/false を返す。

// UTF-8の相対パスを、基準フォルダ（ワイド）基準の絶対ワイドパスへ変換する。
// 変換できない場合は空文字を返す（呼び出し側は読み込み失敗として扱う）。
inline std::wstring ResolveAssetPathUtf8(const std::wstring& baseDirectory,
                                         const std::string& relativePathUtf8) {
    try {
        const std::filesystem::path relative(
            std::u8string(relativePathUtf8.begin(), relativePathUtf8.end()));
        if (relative.is_absolute() || baseDirectory.empty()) {
            return relative.wstring();
        }
        return (std::filesystem::path(baseDirectory) / relative).wstring();
    } catch (...) {
        return {};
    }
}

// ワイドパスの存在確認（例外を投げない）。
inline bool PathExistsNoThrow(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    std::error_code error;
    const bool exists = std::filesystem::exists(std::filesystem::path(path), error);
    return exists && !error;
}

// UTF-8パスの拡張子を小文字で返す（例: ".fbx"）。拡張子が無い場合は空文字。
// ファイルシステム変換を経由しないため、変換例外の心配がない。
inline std::string Utf8ExtensionLower(const std::string& pathUtf8) {
    const std::size_t slash = pathUtf8.find_last_of("/\\");
    const std::size_t dot = pathUtf8.find_last_of('.');
    if (dot == std::string::npos ||
        (slash != std::string::npos && dot < slash)) {
        return {};
    }
    std::string extension = pathUtf8.substr(dot);
    for (char& c : extension) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return extension;
}

// UTF-8パスのファイル名部分を返す（表示用。変換できない場合は元のパス）。
inline std::string Utf8FileName(const std::string& pathUtf8) {
    try {
        const std::filesystem::path path(
            std::u8string(pathUtf8.begin(), pathUtf8.end()));
        const std::u8string name = path.filename().u8string();
        if (!name.empty()) {
            return std::string(name.begin(), name.end());
        }
    } catch (...) {
        // 表示用ラベルなので、失敗したら元のパスをそのまま使う。
    }
    return pathUtf8;
}

// UTF-8のフォルダ部分とファイル名を結合したUTF-8パスを返す。
// 変換できない場合は空文字を返す。
inline std::string JoinUtf8Path(const std::string& directoryUtf8,
                                const std::string& fileNameUtf8) {
    try {
        const std::filesystem::path joined =
            std::filesystem::path(
                std::u8string(directoryUtf8.begin(), directoryUtf8.end())) /
            std::filesystem::path(
                std::u8string(fileNameUtf8.begin(), fileNameUtf8.end()));
        const std::u8string result = joined.generic_u8string();
        return std::string(result.begin(), result.end());
    } catch (...) {
        return {};
    }
}

// UTF-8パスのフォルダ部分を返す（無ければ空文字）。
inline std::string Utf8ParentPath(const std::string& pathUtf8) {
    try {
        const std::filesystem::path path(
            std::u8string(pathUtf8.begin(), pathUtf8.end()));
        const std::u8string parent = path.parent_path().generic_u8string();
        return std::string(parent.begin(), parent.end());
    } catch (...) {
        return {};
    }
}

} // namespace MuDX::Core
