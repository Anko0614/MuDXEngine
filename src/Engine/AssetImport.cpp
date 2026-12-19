#include "AssetImport.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>

#include "../Core/AssetPath.h"
#include "../Core/Log.h"
#include "nlohmann/json.hpp"

namespace MuDX::Engine {

namespace {

using Json = nlohmann::json;

// metaファイル形式のバージョン。
constexpr int kImportMetaVersion = 1;
// クック済みテクスチャ形式のバージョン。
constexpr std::uint32_t kCookedTextureVersion = 1;
constexpr char kCookedTextureMagic[4] = {'M', 'D', 'T', 'X'};
constexpr std::uint32_t kCookedModelVersion = 1;
constexpr char kCookedModelMagic[4] = {'M', 'D', 'M', 'S'};

bool ReadTextFileNoThrow(const std::wstring& path, std::string& out) {
    try {
        std::ifstream input(std::filesystem::path(path), std::ios::binary);
        if (!input) {
            return false;
        }
        out.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        return true;
    } catch (...) {
        return false;
    }
}

std::string CompressionToString(TextureCompression compression) {
    switch (compression) {
    case TextureCompression::Auto: return "Auto";
    case TextureCompression::None: return "None";
    case TextureCompression::Bc7: return "BC7";
    case TextureCompression::Bc3: return "BC3";
    case TextureCompression::Bc1: return "BC1";
    case TextureCompression::Bc5: return "BC5";
    case TextureCompression::Bc4: return "BC4";
    }
    return "Auto";
}

TextureCompression CompressionFromString(const std::string& text) {
    if (text == "None") {
        return TextureCompression::None;
    }
    if (text == "BC7") {
        return TextureCompression::Bc7;
    }
    if (text == "BC3") {
        return TextureCompression::Bc3;
    }
    if (text == "BC1") {
        return TextureCompression::Bc1;
    }
    if (text == "BC5") {
        return TextureCompression::Bc5;
    }
    if (text == "BC4") {
        return TextureCompression::Bc4;
    }
    return TextureCompression::Auto;
}

float ClampFinite(float value, float minValue, float maxValue, float fallback) {
    if (!std::isfinite(value)) {
        return fallback;
    }
    return std::clamp(value, minValue, maxValue);
}

// ハッシュを16進文字列にする（キャッシュファイル名用）。
std::string HashToHex(std::uint64_t hash) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(16);
    for (int i = 15; i >= 0; --i) {
        out.push_back(kDigits[(hash >> (i * 4)) & 0xF]);
    }
    return out;
}

std::uint64_t MixHash(std::uint64_t hash, std::uint64_t value) {
    // FNV-1a風に値のバイト列を混ぜる。
    for (int i = 0; i < 8; ++i) {
        hash ^= (value >> (i * 8)) & 0xFF;
        hash *= 1099511628211ull;
    }
    return hash;
}

void AppendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF));
    }
}

void AppendU64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF));
    }
}

void AppendF32(std::vector<std::uint8_t>& out, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    AppendU32(out, bits);
}

struct ByteReader {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t offset = 0;

    bool ReadBytes(std::size_t count, const std::uint8_t*& out) {
        if (offset + count > size || offset + count < offset) {
            return false;
        }
        out = data + offset;
        offset += count;
        return true;
    }
    bool ReadU32(std::uint32_t& out) {
        const std::uint8_t* p = nullptr;
        if (!ReadBytes(4, p)) {
            return false;
        }
        out = static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
              (static_cast<std::uint32_t>(p[2]) << 16) |
              (static_cast<std::uint32_t>(p[3]) << 24);
        return true;
    }
    bool ReadU64(std::uint64_t& out) {
        const std::uint8_t* p = nullptr;
        if (!ReadBytes(8, p)) {
            return false;
        }
        out = 0;
        for (int i = 0; i < 8; ++i) {
            out |= static_cast<std::uint64_t>(p[i]) << (i * 8);
        }
        return true;
    }
    bool ReadF32(float& out) {
        std::uint32_t bits = 0;
        if (!ReadU32(bits)) {
            return false;
        }
        std::memcpy(&out, &bits, sizeof(out));
        return true;
    }
};

} // namespace

std::string ImportMetaPath(const std::string& assetRelativePath) {
    return assetRelativePath + ".meta.json";
}

bool IsImportMetaPath(const std::string& path) {
    const std::string lower = [&path] {
        std::string result = path;
        for (char& c : result) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        return result;
    }();
    static constexpr const char* kSuffix = ".meta.json";
    const std::size_t suffixLength = std::strlen(kSuffix);
    return lower.size() >= suffixLength &&
           lower.compare(lower.size() - suffixLength, suffixLength, kSuffix) == 0;
}

bool ParseTextureImportSettings(const std::string& jsonText, TextureImportSettings& out) {
    out = TextureImportSettings{};
    const Json json = Json::parse(jsonText, nullptr, false);
    if (json.is_discarded() || !json.is_object()) {
        return false;
    }
    if (json.contains("version") && json["version"].is_number_integer() &&
        json["version"].get<int>() > kImportMetaVersion) {
        return false; // 未来形式は既定値で読む
    }
    if (json.contains("compression") && json["compression"].is_string()) {
        out.compression = CompressionFromString(json["compression"].get<std::string>());
    }
    if (json.contains("maxSize") && json["maxSize"].is_number()) {
        const double value = json["maxSize"].get<double>();
        if (std::isfinite(value) && value >= 0.0) {
            out.maxSize = static_cast<std::uint32_t>(std::min(value, 16384.0));
        }
    }
    if (json.contains("srgb") && json["srgb"].is_boolean()) {
        out.srgbSpecified = true;
        out.srgb = json["srgb"].get<bool>();
    }
    if (json.contains("generateMips") && json["generateMips"].is_boolean()) {
        out.generateMipsSpecified = true;
        out.generateMips = json["generateMips"].get<bool>();
    }
    return true;
}

std::string SerializeTextureImportSettings(const TextureImportSettings& settings) {
    Json json;
    json["version"] = kImportMetaVersion;
    json["compression"] = CompressionToString(settings.compression);
    json["maxSize"] = settings.maxSize;
    if (settings.srgbSpecified) {
        json["srgb"] = settings.srgb;
    }
    if (settings.generateMipsSpecified) {
        json["generateMips"] = settings.generateMips;
    }
    return json.dump(2, ' ', false, Json::error_handler_t::replace);
}

bool ParseModelImportSettings(const std::string& jsonText, ModelImportSettings& out) {
    out = ModelImportSettings{};
    const Json json = Json::parse(jsonText, nullptr, false);
    if (json.is_discarded() || !json.is_object()) {
        return false;
    }
    if (json.contains("version") && json["version"].is_number_integer() &&
        json["version"].get<int>() > kImportMetaVersion) {
        return false;
    }
    if (json.contains("lodEnabled") && json["lodEnabled"].is_boolean()) {
        out.lodEnabled = json["lodEnabled"].get<bool>();
    }
    if (json.contains("lodLevels") && json["lodLevels"].is_number()) {
        const double value = json["lodLevels"].get<double>();
        if (std::isfinite(value)) {
            out.lodLevels = std::clamp(static_cast<int>(value), 0, 2);
        }
    }
    if (json.contains("lod1Ratio") && json["lod1Ratio"].is_number()) {
        out.lod1Ratio = ClampFinite(json["lod1Ratio"].get<float>(), 0.05f, 0.95f, 0.5f);
    }
    if (json.contains("lod2Ratio") && json["lod2Ratio"].is_number()) {
        out.lod2Ratio = ClampFinite(json["lod2Ratio"].get<float>(), 0.02f, 0.9f, 0.25f);
    }
    if (out.lod2Ratio >= out.lod1Ratio) {
        out.lod2Ratio = out.lod1Ratio * 0.5f;
    }
    return true;
}

std::string SerializeModelImportSettings(const ModelImportSettings& settings) {
    Json json;
    json["version"] = kImportMetaVersion;
    json["lodEnabled"] = settings.lodEnabled;
    json["lodLevels"] = std::clamp(settings.lodLevels, 0, 2);
    json["lod1Ratio"] = ClampFinite(settings.lod1Ratio, 0.05f, 0.95f, 0.5f);
    json["lod2Ratio"] = ClampFinite(settings.lod2Ratio, 0.02f, 0.9f, 0.25f);
    return json.dump(2, ' ', false, Json::error_handler_t::replace);
}

TextureImportSettings LoadTextureImportSettings(const std::wstring& assetBaseDirectory,
                                                const std::string& assetRelativePath) {
    TextureImportSettings settings;
    std::string text;
    const std::wstring metaPath =
        Core::ResolveAssetPathUtf8(assetBaseDirectory, ImportMetaPath(assetRelativePath));
    if (!metaPath.empty() && ReadTextFileNoThrow(metaPath, text)) {
        ParseTextureImportSettings(text, settings);
    }
    return settings;
}

ModelImportSettings LoadModelImportSettings(const std::wstring& assetBaseDirectory,
                                            const std::string& assetRelativePath) {
    ModelImportSettings settings;
    std::string text;
    const std::wstring metaPath =
        Core::ResolveAssetPathUtf8(assetBaseDirectory, ImportMetaPath(assetRelativePath));
    if (!metaPath.empty() && ReadTextFileNoThrow(metaPath, text)) {
        ParseModelImportSettings(text, settings);
    }
    return settings;
}

bool SaveTextureImportSettings(const std::wstring& assetBaseDirectory,
                               const std::string& assetRelativePath,
                               const TextureImportSettings& settings) {
    const std::wstring metaPath =
        Core::ResolveAssetPathUtf8(assetBaseDirectory, ImportMetaPath(assetRelativePath));
    if (metaPath.empty()) {
        return false;
    }
    const std::string text = SerializeTextureImportSettings(settings);
    return WriteFileBytesAtomically(
        metaPath, std::vector<std::uint8_t>(text.begin(), text.end()));
}

bool SaveModelImportSettings(const std::wstring& assetBaseDirectory,
                             const std::string& assetRelativePath,
                             const ModelImportSettings& settings) {
    const std::wstring metaPath =
        Core::ResolveAssetPathUtf8(assetBaseDirectory, ImportMetaPath(assetRelativePath));
    if (metaPath.empty()) {
        return false;
    }
    const std::string text = SerializeModelImportSettings(settings);
    return WriteFileBytesAtomically(
        metaPath, std::vector<std::uint8_t>(text.begin(), text.end()));
}

TextureProcessOptions ResolveTextureProcessOptions(const TextureImportSettings& settings,
                                                   TextureUsage usage, bool defaultSrgb,
                                                   const TextureFormatSupport& support) {
    TextureProcessOptions options;
    options.srgb = settings.srgbSpecified ? settings.srgb : defaultSrgb;
    options.isNormal = usage == TextureUsage::Normal;
    options.maxSize = settings.maxSize;

    TextureCompression compression = settings.compression;
    if (compression == TextureCompression::Auto) {
        switch (usage) {
        case TextureUsage::Color:
            compression = TextureCompression::Bc7;
            break;
        case TextureUsage::Normal:
            compression = TextureCompression::Bc5;
            break;
        case TextureUsage::Data:
            compression = TextureCompression::Bc7;
            break;
        case TextureUsage::Sprite:
            compression = TextureCompression::None;
            break;
        }
    }
    // GPUが対応していない形式は下位形式へ落とす。
    switch (compression) {
    case TextureCompression::Bc7:
        options.format = support.bc7 ? TextureFormatKind::Bc7
                         : support.bc3 ? TextureFormatKind::Bc3
                                       : TextureFormatKind::Rgba8;
        break;
    case TextureCompression::Bc3:
        options.format = support.bc3 ? TextureFormatKind::Bc3 : TextureFormatKind::Rgba8;
        break;
    case TextureCompression::Bc1:
        options.format = support.bc1 ? TextureFormatKind::Bc1 : TextureFormatKind::Rgba8;
        break;
    case TextureCompression::Bc5:
        options.format = support.bc5 ? TextureFormatKind::Bc5 : TextureFormatKind::Rgba8;
        break;
    case TextureCompression::Bc4:
        options.format = support.bc4 ? TextureFormatKind::Bc4 : TextureFormatKind::Rgba8;
        break;
    case TextureCompression::None:
    case TextureCompression::Auto:
        options.format = TextureFormatKind::Rgba8;
        break;
    }
    // 法線はsRGBにしない（データとして読む）。BC5/BC4もsRGB形式が無い。
    if (options.isNormal || options.format == TextureFormatKind::Bc5 ||
        options.format == TextureFormatKind::Bc4) {
        options.srgb = false;
    }
    options.generateMips = settings.generateMipsSpecified
                               ? settings.generateMips
                               : options.format != TextureFormatKind::Rgba8;
    return options;
}

std::uint64_t TextureSettingsFingerprint(const TextureProcessOptions& options) {
    std::uint64_t hash = 1469598103934665603ull;
    hash = MixHash(hash, static_cast<std::uint64_t>(options.format));
    hash = MixHash(hash, options.srgb ? 1 : 0);
    hash = MixHash(hash, options.isNormal ? 1 : 0);
    hash = MixHash(hash, options.generateMips ? 1 : 0);
    hash = MixHash(hash, options.maxSize);
    hash = MixHash(hash, kCookedTextureVersion);
    return hash;
}

std::uint64_t ModelSettingsFingerprint(const ModelImportSettings& settings) {
    std::uint64_t hash = 1469598103934665603ull;
    hash = MixHash(hash, settings.lodEnabled ? 1 : 0);
    hash = MixHash(hash, static_cast<std::uint64_t>(std::clamp(settings.lodLevels, 0, 2)));
    const auto floatBits = [](float v) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        return static_cast<std::uint64_t>(bits);
    };
    hash = MixHash(hash, floatBits(ClampFinite(settings.lod1Ratio, 0.05f, 0.95f, 0.5f)));
    hash = MixHash(hash, floatBits(ClampFinite(settings.lod2Ratio, 0.02f, 0.9f, 0.25f)));
    return hash;
}

std::uint64_t HashBytes(const std::uint8_t* data, std::size_t size) {
    std::uint64_t hash = 1469598103934665603ull;
    if (data != nullptr) {
        for (std::size_t i = 0; i < size; ++i) {
            hash ^= data[i];
            hash *= 1099511628211ull;
        }
    }
    return hash;
}

std::wstring ImportCacheDirectory(const std::wstring& assetBaseDirectory) {
    if (assetBaseDirectory.empty()) {
        return {};
    }
    try {
        return (std::filesystem::path(assetBaseDirectory) / L".mudx" / L"import").wstring();
    } catch (...) {
        return {};
    }
}

namespace {

std::wstring CacheFilePath(const std::wstring& assetBaseDirectory,
                           const std::string& assetRelativePath,
                           std::uint64_t contentHash, std::uint64_t settingsFingerprint,
                           const wchar_t* extension) {
    const std::wstring dir = ImportCacheDirectory(assetBaseDirectory);
    if (dir.empty()) {
        return {};
    }
    const std::uint64_t pathHash = HashBytes(
        reinterpret_cast<const std::uint8_t*>(assetRelativePath.data()),
        assetRelativePath.size());
    const std::string name = HashToHex(pathHash) + "_" + HashToHex(contentHash) + "_" +
                             HashToHex(settingsFingerprint);
    try {
        std::filesystem::path file = std::filesystem::path(dir) /
                                     std::filesystem::path(std::u8string(
                                         name.begin(), name.end()));
        file += extension;
        return file.wstring();
    } catch (...) {
        return {};
    }
}

} // namespace

std::wstring TextureCacheFilePath(const std::wstring& assetBaseDirectory,
                                  const std::string& assetRelativePath,
                                  std::uint64_t contentHash,
                                  std::uint64_t settingsFingerprint) {
    return CacheFilePath(assetBaseDirectory, assetRelativePath, contentHash,
                         settingsFingerprint, L".texbin");
}

std::wstring ModelCacheFilePath(const std::wstring& assetBaseDirectory,
                                const std::string& assetRelativePath,
                                std::uint64_t contentHash,
                                std::uint64_t settingsFingerprint) {
    return CacheFilePath(assetBaseDirectory, assetRelativePath, contentHash,
                         settingsFingerprint, L".meshbin");
}

bool ReadFileBytes(const std::wstring& path, std::vector<std::uint8_t>& out) {
    out.clear();
    if (path.empty()) {
        return false;
    }
    try {
        std::error_code error;
        const std::uintmax_t size = std::filesystem::file_size(std::filesystem::path(path), error);
        if (error || size > 512ull * 1024 * 1024) {
            return false; // 異常に大きなファイルは読まない
        }
        std::ifstream input(std::filesystem::path(path), std::ios::binary);
        if (!input) {
            return false;
        }
        out.resize(static_cast<std::size_t>(size));
        if (size > 0 && !input.read(reinterpret_cast<char*>(out.data()),
                                    static_cast<std::streamsize>(size))) {
            out.clear();
            return false;
        }
        return true;
    } catch (...) {
        out.clear();
        return false;
    }
}

bool WriteFileBytesAtomically(const std::wstring& path,
                              const std::vector<std::uint8_t>& bytes) {
    if (path.empty()) {
        return false;
    }
    try {
        const std::filesystem::path target(path);
        std::error_code error;
        std::filesystem::create_directories(target.parent_path(), error);
        std::filesystem::path temp = target;
        temp += L".mudx-tmp";
        {
            std::ofstream output(temp, std::ios::binary | std::ios::trunc);
            if (!output) {
                return false;
            }
            if (!bytes.empty()) {
                output.write(reinterpret_cast<const char*>(bytes.data()),
                             static_cast<std::streamsize>(bytes.size()));
            }
            output.flush();
            if (!output) {
                std::filesystem::remove(temp, error);
                return false;
            }
        }
        std::filesystem::rename(temp, target, error);
        if (error) {
            // 上書きrenameが使えない場合は削除してから移動する。
            std::filesystem::remove(target, error);
            error.clear();
            std::filesystem::rename(temp, target, error);
            if (error) {
                std::filesystem::remove(temp, error);
                return false;
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

std::vector<std::uint8_t> SerializeCookedTexture(const ProcessedTexture& texture,
                                                 std::uint64_t contentHash,
                                                 std::uint64_t settingsFingerprint) {
    std::vector<std::uint8_t> out;
    if (!texture.IsValid()) {
        return out;
    }
    out.insert(out.end(), kCookedTextureMagic, kCookedTextureMagic + 4);
    AppendU32(out, kCookedTextureVersion);
    AppendU64(out, contentHash);
    AppendU64(out, settingsFingerprint);
    AppendU32(out, static_cast<std::uint32_t>(texture.format));
    AppendU32(out, texture.srgb ? 1 : 0);
    AppendU32(out, texture.width);
    AppendU32(out, texture.height);
    AppendU32(out, texture.hasAlpha ? 1 : 0);
    AppendF32(out, texture.midAlphaRatio);
    AppendU32(out, texture.MipLevels());
    // ミップデータ全体のチェックサム（破損検出用）。
    std::uint64_t payloadChecksum = 1469598103934665603ull;
    for (const std::vector<std::uint8_t>& mip : texture.mipData) {
        payloadChecksum = MixHash(payloadChecksum, HashBytes(mip));
    }
    AppendU64(out, payloadChecksum);
    for (const std::vector<std::uint8_t>& mip : texture.mipData) {
        AppendU32(out, static_cast<std::uint32_t>(mip.size()));
        out.insert(out.end(), mip.begin(), mip.end());
    }
    return out;
}

bool ParseCookedTexture(const std::vector<std::uint8_t>& bytes,
                        std::uint64_t expectedContentHash,
                        std::uint64_t expectedSettingsFingerprint,
                        ProcessedTexture& out) {
    out = ProcessedTexture{};
    ByteReader reader{bytes.data(), bytes.size(), 0};
    const std::uint8_t* magic = nullptr;
    if (!reader.ReadBytes(4, magic) ||
        std::memcmp(magic, kCookedTextureMagic, 4) != 0) {
        return false;
    }
    std::uint32_t version = 0;
    std::uint64_t contentHash = 0;
    std::uint64_t fingerprint = 0;
    std::uint32_t formatValue = 0;
    std::uint32_t srgbValue = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t hasAlphaValue = 0;
    float midAlphaRatio = 0.0f;
    std::uint32_t mipLevels = 0;
    std::uint64_t payloadChecksum = 0;
    if (!reader.ReadU32(version) || version != kCookedTextureVersion ||
        !reader.ReadU64(contentHash) || contentHash != expectedContentHash ||
        !reader.ReadU64(fingerprint) || fingerprint != expectedSettingsFingerprint ||
        !reader.ReadU32(formatValue) || !reader.ReadU32(srgbValue) ||
        !reader.ReadU32(width) || !reader.ReadU32(height) ||
        !reader.ReadU32(hasAlphaValue) || !reader.ReadF32(midAlphaRatio) ||
        !reader.ReadU32(mipLevels) || !reader.ReadU64(payloadChecksum)) {
        return false;
    }
    if (formatValue > static_cast<std::uint32_t>(TextureFormatKind::Bc7) || width == 0 ||
        height == 0 || width > 16384 || height > 16384 ||
        static_cast<std::uint64_t>(width) * height > 64ull * 1024 * 1024 ||
        mipLevels == 0 || mipLevels > 16 ||
        mipLevels > FullMipLevels(width, height) || !std::isfinite(midAlphaRatio) ||
        midAlphaRatio < 0.0f || midAlphaRatio > 1.0f) {
        return false;
    }
    const TextureFormatKind format = static_cast<TextureFormatKind>(formatValue);
    ProcessedTexture texture;
    texture.format = format;
    texture.srgb = srgbValue != 0;
    texture.width = width;
    texture.height = height;
    texture.hasAlpha = hasAlphaValue != 0;
    texture.midAlphaRatio = midAlphaRatio;
    texture.mipData.reserve(mipLevels);
    for (std::uint32_t level = 0; level < mipLevels; ++level) {
        std::uint32_t mipSize = 0;
        if (!reader.ReadU32(mipSize)) {
            return false;
        }
        std::uint32_t mipWidth = 0;
        std::uint32_t mipHeight = 0;
        MipDimensions(width, height, level, mipWidth, mipHeight);
        const std::uint64_t expectedSize =
            EstimateTextureFormatBytes(format, mipWidth, mipHeight, 1);
        if (mipSize != expectedSize) {
            return false; // 寸法と合わないデータは壊れている
        }
        const std::uint8_t* mipBytes = nullptr;
        if (!reader.ReadBytes(mipSize, mipBytes)) {
            return false;
        }
        texture.mipData.emplace_back(mipBytes, mipBytes + mipSize);
    }
    if (reader.offset != reader.size) {
        return false; // 余分なデータがある場合は壊れているとみなす
    }
    // ミップデータのチェックサム照合（1バイトでも壊れていれば無効）。
    std::uint64_t actualChecksum = 1469598103934665603ull;
    for (const std::vector<std::uint8_t>& mip : texture.mipData) {
        actualChecksum = MixHash(actualChecksum, HashBytes(mip));
    }
    if (actualChecksum != payloadChecksum) {
        return false;
    }
    out = std::move(texture);
    return true;
}

namespace {

void AppendString(std::vector<std::uint8_t>& out, const std::string& text) {
    AppendU32(out, static_cast<std::uint32_t>(text.size()));
    out.insert(out.end(), text.begin(), text.end());
}

void AppendBytes(std::vector<std::uint8_t>& out, const std::vector<std::uint8_t>& bytes) {
    AppendU32(out, static_cast<std::uint32_t>(bytes.size()));
    out.insert(out.end(), bytes.begin(), bytes.end());
}

void AppendVec3(std::vector<std::uint8_t>& out, const Core::Vec3& v) {
    AppendF32(out, v.x);
    AppendF32(out, v.y);
    AppendF32(out, v.z);
}

void AppendMat4(std::vector<std::uint8_t>& out, const Core::Mat4& mat) {
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            AppendF32(out, mat.m[i][j]);
        }
    }
}

void AppendTextureInfo(std::vector<std::uint8_t>& out, const ModelTextureInfo& info) {
    AppendString(out, info.fileName);
    AppendBytes(out, info.embedded);
}

bool ReadString(ByteReader& reader, std::string& out) {
    std::uint32_t size = 0;
    if (!reader.ReadU32(size) || size > 1024 * 1024) {
        return false;
    }
    const std::uint8_t* p = nullptr;
    if (!reader.ReadBytes(size, p)) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(p), size);
    return true;
}

bool ReadByteVector(ByteReader& reader, std::vector<std::uint8_t>& out) {
    std::uint32_t size = 0;
    if (!reader.ReadU32(size) || size > 256u * 1024 * 1024) {
        return false;
    }
    const std::uint8_t* p = nullptr;
    if (!reader.ReadBytes(size, p)) {
        return false;
    }
    out.assign(p, p + size);
    return true;
}

bool ReadVec3(ByteReader& reader, Core::Vec3& out) {
    return reader.ReadF32(out.x) && reader.ReadF32(out.y) && reader.ReadF32(out.z);
}

bool ReadMat4(ByteReader& reader, Core::Mat4& out) {
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            if (!reader.ReadF32(out.m[i][j])) {
                return false;
            }
        }
    }
    return true;
}

bool ReadTextureInfo(ByteReader& reader, ModelTextureInfo& out) {
    return ReadString(reader, out.fileName) && ReadByteVector(reader, out.embedded);
}

bool IsFiniteVec3(const Core::Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool IsFiniteMat4(const Core::Mat4& mat) {
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            if (!std::isfinite(mat.m[i][j])) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

std::vector<std::uint8_t> SerializeCookedModel(const CookedModelData& model,
                                               std::uint64_t contentHash,
                                               std::uint64_t settingsFingerprint) {
    std::vector<std::uint8_t> out;
    if (model.vertices.empty() || model.indices.empty()) {
        return out;
    }
    out.insert(out.end(), kCookedModelMagic, kCookedModelMagic + 4);
    AppendU32(out, kCookedModelVersion);
    AppendU64(out, contentHash);
    AppendU64(out, settingsFingerprint);
    // 本体（チェックサム対象）はここから。
    const std::size_t payloadStart = out.size();
    AppendU32(out, static_cast<std::uint32_t>(model.vertices.size()));
    for (const ModelVertex& v : model.vertices) {
        AppendVec3(out, v.position);
        AppendVec3(out, v.normal);
        AppendF32(out, v.uv.x);
        AppendF32(out, v.uv.y);
        AppendF32(out, v.color.r);
        AppendF32(out, v.color.g);
        AppendF32(out, v.color.b);
        AppendF32(out, v.color.a);
        for (int b = 0; b < 4; ++b) {
            AppendU32(out, v.boneIndices[b]);
        }
        for (int b = 0; b < 4; ++b) {
            AppendF32(out, v.boneWeights[b]);
        }
        AppendVec3(out, v.tangent);
        AppendF32(out, v.tangentSign);
    }
    AppendU32(out, static_cast<std::uint32_t>(model.indices.size()));
    for (const std::uint32_t index : model.indices) {
        AppendU32(out, index);
    }
    AppendU32(out, static_cast<std::uint32_t>(model.subMeshes.size()));
    for (const ModelSubMesh& sub : model.subMeshes) {
        AppendU32(out, sub.indexOffset);
        AppendU32(out, sub.indexCount);
        AppendTextureInfo(out, sub.texture);
        AppendU32(out, sub.alphaCutout ? 1 : 0);
        AppendTextureInfo(out, sub.normalTexture);
        AppendTextureInfo(out, sub.roughnessTexture);
        AppendTextureInfo(out, sub.metallicTexture);
        AppendTextureInfo(out, sub.ambientOcclusionTexture);
        AppendF32(out, sub.roughness);
        AppendF32(out, sub.metallic);
        AppendF32(out, sub.ambientOcclusion);
        AppendF32(out, sub.normalScale);
        AppendTextureInfo(out, sub.emissiveTexture);
        AppendF32(out, sub.emissiveColor.r);
        AppendF32(out, sub.emissiveColor.g);
        AppendF32(out, sub.emissiveColor.b);
        AppendF32(out, sub.emissiveColor.a);
        AppendF32(out, sub.emissiveIntensity);
    }
    AppendU32(out, static_cast<std::uint32_t>(model.skeleton.bones.size()));
    for (const ModelBone& bone : model.skeleton.bones) {
        AppendString(out, bone.name);
        AppendU32(out, static_cast<std::uint32_t>(bone.parent));
        AppendMat4(out, bone.bindLocal);
        AppendMat4(out, bone.bindWorld);
        AppendMat4(out, bone.inverseBind);
    }
    AppendU32(out, static_cast<std::uint32_t>(model.skeleton.blendShapes.size()));
    for (const ModelBlendShapeChannel& channel : model.skeleton.blendShapes) {
        AppendString(out, channel.name);
        AppendF32(out, channel.defaultWeight);
        AppendU32(out, static_cast<std::uint32_t>(channel.entries.size()));
        for (const ModelBlendShapeChannel::Entry& entry : channel.entries) {
            AppendU32(out, entry.vertex);
            AppendVec3(out, entry.positionOffset);
            AppendVec3(out, entry.normalOffset);
        }
    }
    AppendU32(out, static_cast<std::uint32_t>(model.lods.size()));
    for (const LodMeshData& lod : model.lods) {
        AppendF32(out, lod.maxError);
        AppendU32(out, static_cast<std::uint32_t>(lod.indices.size()));
        for (const std::uint32_t index : lod.indices) {
            AppendU32(out, index);
        }
        AppendU32(out, static_cast<std::uint32_t>(lod.subMeshOffsets.size()));
        for (std::size_t s = 0; s < lod.subMeshOffsets.size(); ++s) {
            AppendU32(out, lod.subMeshOffsets[s]);
            AppendU32(out, lod.subMeshCounts[s]);
        }
    }
    // 本体のチェックサムを末尾へ付ける（破損検出用）。
    const std::uint64_t checksum =
        HashBytes(out.data() + payloadStart, out.size() - payloadStart);
    AppendU64(out, checksum);
    return out;
}

bool ParseCookedModel(const std::vector<std::uint8_t>& bytes,
                      std::uint64_t expectedContentHash,
                      std::uint64_t expectedSettingsFingerprint, CookedModelData& out) {
    out = CookedModelData{};
    ByteReader reader{bytes.data(), bytes.size(), 0};
    const std::uint8_t* magic = nullptr;
    if (!reader.ReadBytes(4, magic) ||
        std::memcmp(magic, kCookedModelMagic, 4) != 0) {
        return false;
    }
    std::uint32_t version = 0;
    std::uint64_t contentHash = 0;
    std::uint64_t fingerprint = 0;
    if (!reader.ReadU32(version) || version != kCookedModelVersion ||
        !reader.ReadU64(contentHash) || contentHash != expectedContentHash ||
        !reader.ReadU64(fingerprint) || fingerprint != expectedSettingsFingerprint) {
        return false;
    }
    const std::size_t payloadStart = reader.offset;
    CookedModelData model;
    std::uint32_t vertexCount = 0;
    if (!reader.ReadU32(vertexCount) || vertexCount == 0 || vertexCount > 4000000) {
        return false;
    }
    model.vertices.resize(vertexCount);
    for (ModelVertex& v : model.vertices) {
        if (!ReadVec3(reader, v.position) || !ReadVec3(reader, v.normal) ||
            !reader.ReadF32(v.uv.x) || !reader.ReadF32(v.uv.y) ||
            !reader.ReadF32(v.color.r) || !reader.ReadF32(v.color.g) ||
            !reader.ReadF32(v.color.b) || !reader.ReadF32(v.color.a)) {
            return false;
        }
        for (int b = 0; b < 4; ++b) {
            if (!reader.ReadU32(v.boneIndices[b])) {
                return false;
            }
        }
        for (int b = 0; b < 4; ++b) {
            if (!reader.ReadF32(v.boneWeights[b]) || !std::isfinite(v.boneWeights[b])) {
                return false;
            }
        }
        if (!ReadVec3(reader, v.tangent) || !reader.ReadF32(v.tangentSign) ||
            !IsFiniteVec3(v.position) || !IsFiniteVec3(v.normal) ||
            !std::isfinite(v.uv.x) || !std::isfinite(v.uv.y)) {
            return false;
        }
    }
    std::uint32_t indexCount = 0;
    if (!reader.ReadU32(indexCount) || indexCount == 0 || indexCount > 16000000 ||
        indexCount % 3 != 0) {
        return false;
    }
    model.indices.resize(indexCount);
    for (std::uint32_t& index : model.indices) {
        if (!reader.ReadU32(index) || index >= vertexCount) {
            return false;
        }
    }
    std::uint32_t subMeshCount = 0;
    if (!reader.ReadU32(subMeshCount) || subMeshCount > 4096) {
        return false;
    }
    model.subMeshes.resize(subMeshCount);
    for (ModelSubMesh& sub : model.subMeshes) {
        std::uint32_t alphaCutout = 0;
        if (!reader.ReadU32(sub.indexOffset) || !reader.ReadU32(sub.indexCount) ||
            sub.indexOffset > indexCount || sub.indexCount > indexCount ||
            sub.indexOffset + sub.indexCount > indexCount ||
            !ReadTextureInfo(reader, sub.texture) || !reader.ReadU32(alphaCutout) ||
            !ReadTextureInfo(reader, sub.normalTexture) ||
            !ReadTextureInfo(reader, sub.roughnessTexture) ||
            !ReadTextureInfo(reader, sub.metallicTexture) ||
            !ReadTextureInfo(reader, sub.ambientOcclusionTexture) ||
            !reader.ReadF32(sub.roughness) || !reader.ReadF32(sub.metallic) ||
            !reader.ReadF32(sub.ambientOcclusion) || !reader.ReadF32(sub.normalScale) ||
            !ReadTextureInfo(reader, sub.emissiveTexture) ||
            !reader.ReadF32(sub.emissiveColor.r) || !reader.ReadF32(sub.emissiveColor.g) ||
            !reader.ReadF32(sub.emissiveColor.b) || !reader.ReadF32(sub.emissiveColor.a) ||
            !reader.ReadF32(sub.emissiveIntensity)) {
            return false;
        }
        sub.alphaCutout = alphaCutout != 0;
    }
    std::uint32_t boneCount = 0;
    if (!reader.ReadU32(boneCount) || boneCount > 4096) {
        return false;
    }
    model.skeleton.bones.resize(boneCount);
    for (std::uint32_t b = 0; b < boneCount; ++b) {
        ModelBone& bone = model.skeleton.bones[b];
        std::uint32_t parent = 0;
        if (!ReadString(reader, bone.name) || !reader.ReadU32(parent) ||
            !ReadMat4(reader, bone.bindLocal) || !ReadMat4(reader, bone.bindWorld) ||
            !ReadMat4(reader, bone.inverseBind) || !IsFiniteMat4(bone.bindLocal) ||
            !IsFiniteMat4(bone.bindWorld) || !IsFiniteMat4(bone.inverseBind)) {
            return false;
        }
        bone.parent = static_cast<int>(parent);
        if (bone.parent < -1 || bone.parent >= static_cast<int>(boneCount) ||
            bone.parent == static_cast<int>(b)) {
            return false;
        }
    }
    std::uint32_t blendShapeCount = 0;
    if (!reader.ReadU32(blendShapeCount) || blendShapeCount > 4096) {
        return false;
    }
    model.skeleton.blendShapes.resize(blendShapeCount);
    for (ModelBlendShapeChannel& channel : model.skeleton.blendShapes) {
        std::uint32_t entryCount = 0;
        if (!ReadString(reader, channel.name) || !reader.ReadF32(channel.defaultWeight) ||
            !reader.ReadU32(entryCount) || entryCount > vertexCount) {
            return false;
        }
        channel.entries.resize(entryCount);
        for (ModelBlendShapeChannel::Entry& entry : channel.entries) {
            if (!reader.ReadU32(entry.vertex) || entry.vertex >= vertexCount ||
                !ReadVec3(reader, entry.positionOffset) ||
                !ReadVec3(reader, entry.normalOffset) ||
                !IsFiniteVec3(entry.positionOffset) || !IsFiniteVec3(entry.normalOffset)) {
                return false;
            }
        }
    }
    std::uint32_t lodCount = 0;
    if (!reader.ReadU32(lodCount) || lodCount > 2) {
        return false;
    }
    model.lods.resize(lodCount);
    for (LodMeshData& lod : model.lods) {
        std::uint32_t lodIndexCount = 0;
        if (!reader.ReadF32(lod.maxError) || !reader.ReadU32(lodIndexCount) ||
            lodIndexCount == 0 || lodIndexCount > indexCount || lodIndexCount % 3 != 0) {
            return false;
        }
        lod.indices.resize(lodIndexCount);
        for (std::uint32_t& index : lod.indices) {
            if (!reader.ReadU32(index) || index >= vertexCount) {
                return false;
            }
        }
        std::uint32_t rangeCount = 0;
        if (!reader.ReadU32(rangeCount) || rangeCount != subMeshCount) {
            return false;
        }
        lod.subMeshOffsets.resize(rangeCount);
        lod.subMeshCounts.resize(rangeCount);
        for (std::uint32_t s = 0; s < rangeCount; ++s) {
            if (!reader.ReadU32(lod.subMeshOffsets[s]) ||
                !reader.ReadU32(lod.subMeshCounts[s]) ||
                lod.subMeshOffsets[s] > lodIndexCount ||
                lod.subMeshCounts[s] > lodIndexCount ||
                lod.subMeshOffsets[s] + lod.subMeshCounts[s] > lodIndexCount) {
                return false;
            }
        }
        lod.triangleCount = lodIndexCount / 3;
    }
    std::uint64_t checksum = 0;
    if (!reader.ReadU64(checksum) || reader.offset != reader.size) {
        return false;
    }
    const std::uint64_t actual =
        HashBytes(bytes.data() + payloadStart, bytes.size() - payloadStart - 8);
    if (actual != checksum) {
        return false;
    }
    out = std::move(model);
    return true;
}

} // namespace MuDX::Engine
