#include "TextureImporter.h"

#include "../Core/Log.h"
#include "../Graphics/Texture.h"

namespace MuDX::Engine {

TextureImporter::~TextureImporter() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopRequested = true;
    }
    m_condition.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

void TextureImporter::EnsureWorkerStarted() {
    // m_mutex 保持中に呼ぶこと。
    if (m_worker.joinable() || m_workerStartFailed) {
        return;
    }
    try {
        m_worker = std::thread(&TextureImporter::WorkerMain, this);
    } catch (...) {
        // スレッドを作れない環境では依頼を即失敗させる（白表示で描く）。
        m_workerStartFailed = true;
        Core::LogError("Texture importer worker thread could not start");
    }
}

void TextureImporter::Request(const std::string& key, const std::string& relativePath,
                              const std::wstring& sourcePath,
                              const std::wstring& assetBaseDirectory,
                              const TextureProcessOptions& options) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_entries.count(key) > 0) {
            return;
        }
        EnsureWorkerStarted();
        Entry entry;
        entry.jobId = m_nextJobId;
        if (m_workerStartFailed) {
            entry.state = State::Failed;
            ++m_generation;
        } else {
            Job job;
            job.key = key;
            job.relativePath = relativePath;
            job.sourcePath = sourcePath;
            job.assetBaseDirectory = assetBaseDirectory;
            job.options = options;
            job.id = m_nextJobId;
            m_jobs.push_back(std::move(job));
        }
        m_entries.emplace(key, std::move(entry));
        ++m_nextJobId;
    }
    m_condition.notify_all();
}

TextureImporter::State TextureImporter::GetState(const std::string& key) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_entries.find(key);
    return it == m_entries.end() ? State::Unknown : it->second.state;
}

bool TextureImporter::Take(const std::string& key, ProcessedTexture& out) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_entries.find(key);
    if (it == m_entries.end() || it->second.state != State::Ready) {
        return false;
    }
    out = std::move(it->second.texture);
    m_entries.erase(it);
    return true;
}

void TextureImporter::Forget(const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_entries.erase(key);
}

std::uint64_t TextureImporter::GetGeneration() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_generation;
}

void TextureImporter::WorkerMain() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_condition.wait(lock, [this] { return m_stopRequested || !m_jobs.empty(); });
            if (m_stopRequested) {
                return;
            }
            job = std::move(m_jobs.front());
            m_jobs.pop_front();
        }
        ProcessedTexture texture;
        bool succeeded = false;
        try {
            succeeded = ImportInternal(job.relativePath, job.sourcePath,
                                       job.assetBaseDirectory, job.options, texture);
        } catch (...) {
            // 変換の例外でワーカースレッドを落とさない。
            succeeded = false;
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto it = m_entries.find(job.key);
            // Forget 後に同じキーが再依頼された場合は古い結果を捨てる。
            if (it != m_entries.end() && it->second.jobId == job.id) {
                it->second.state = succeeded ? State::Ready : State::Failed;
                if (succeeded) {
                    it->second.texture = std::move(texture);
                }
                ++m_generation;
            }
        }
    }
}

bool TextureImporter::ImportSync(const std::string& relativePath,
                                 const std::wstring& sourcePath,
                                 const std::wstring& assetBaseDirectory,
                                 const TextureProcessOptions& options,
                                 ProcessedTexture& out) {
    try {
        return ImportInternal(relativePath, sourcePath, assetBaseDirectory, options, out);
    } catch (...) {
        return false;
    }
}

bool TextureImporter::ImportInternal(const std::string& relativePath,
                                     const std::wstring& sourcePath,
                                     const std::wstring& assetBaseDirectory,
                                     const TextureProcessOptions& options,
                                     ProcessedTexture& out) const {
    out = ProcessedTexture{};
    std::vector<std::uint8_t> sourceBytes;
    if (!ReadFileBytes(sourcePath, sourceBytes)) {
        return false;
    }
    const std::uint64_t contentHash = HashBytes(sourceBytes);
    const std::uint64_t fingerprint = TextureSettingsFingerprint(options);
    const std::wstring cachePath = TextureCacheFilePath(assetBaseDirectory, relativePath,
                                                        contentHash, fingerprint);
    // キャッシュが有効ならデコードと変換を省く。
    if (!cachePath.empty()) {
        std::vector<std::uint8_t> cacheBytes;
        if (ReadFileBytes(cachePath, cacheBytes) &&
            ParseCookedTexture(cacheBytes, contentHash, fingerprint, out)) {
            return true;
        }
    }
    Graphics::DecodedImage image;
    if (!Graphics::DecodeImageMemory(sourceBytes.data(), sourceBytes.size(), image)) {
        return false;
    }
    out = ProcessTexturePixels(image.rgbaPixels.data(), image.width, image.height, options);
    if (!out.IsValid()) {
        return false;
    }
    if (m_cacheWriteEnabled && !cachePath.empty()) {
        const std::vector<std::uint8_t> cooked =
            SerializeCookedTexture(out, contentHash, fingerprint);
        if (!cooked.empty()) {
            // キャッシュ書き込みの失敗は変換自体の失敗にしない。
            WriteFileBytesAtomically(cachePath, cooked);
        }
    }
    return true;
}

} // namespace MuDX::Engine
