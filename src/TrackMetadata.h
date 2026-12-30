#pragma once

#include <cstdint>
#include <filesystem>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace musync {

struct TrackInfo {
    std::filesystem::path filePath;
    std::string title;
    std::string artist;
    std::string albumArtist;
    std::string album;
    std::string genre;
    int year = 0;
    int trackNumber = 0;
    int discNumber = 0;
    int durationSeconds = 0;
    std::string format;

    std::string EffectiveTitle() const;
    std::string EffectiveArtist() const;
    std::string LibraryArtist() const;
    std::string EffectiveAlbum() const;
    std::string FormatAlbumLabel() const;
    std::string FormatTrackLabel() const;
    std::string FormattedDuration() const;
};

struct CoverArt {
    std::vector<uint8_t> data;
    std::string mimeType;
    uint64_t hash = 0;

    bool IsValid() const { return !data.empty() && hash != 0; }
};

// Returns true if the path's extension is a supported audio format.
bool IsAudioFile(const std::filesystem::path& path);

// Reads audio metadata tags (without decoding/storing large cover blobs).
TrackInfo ReadTrackMetadata(const std::filesystem::path& path);

// Reads embedded album cover art (or falls back to folder cover art like cover.jpg/folder.jpg).
CoverArt ReadTrackCoverArt(const std::filesystem::path& path);

// Formats a total duration in seconds as M:SS or H:MM:SS.
std::string FormatDurationSeconds(int totalSeconds);

// Computes FNV-1a 64-bit hash over byte buffer (non-zero if non-empty).
uint64_t HashBytes(const uint8_t* data, size_t size);

// Simple LRU cache for cover art to avoid repeated disk reads on selection changes.
class CoverArtCache {
public:
    explicit CoverArtCache(size_t maxEntries = 64);

    std::shared_ptr<const CoverArt> Get(const std::filesystem::path& trackPath);
    void Clear();

private:
    size_t m_maxEntries;
    using Entry = std::pair<std::string, std::shared_ptr<const CoverArt>>;
    std::list<Entry> m_lru;
    std::unordered_map<std::string, std::list<Entry>::iterator> m_map;
};

} // namespace musync
