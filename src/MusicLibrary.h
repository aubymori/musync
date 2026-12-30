#pragma once

#include "TrackMetadata.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace musync {

struct PlaylistSummary {
    std::filesystem::path filePath;
    std::string displayName;
    size_t trackCount = 0;
};

struct LibraryAlbum {
    std::string name;
    int year = 0;
    std::vector<size_t> trackIndices; // Indices into MusicLibrary::Tracks(), sorted by disc, track, title

    std::string FormatLabel() const;
};

struct LibraryArtist {
    std::string name;
    std::vector<LibraryAlbum> albums; // Sorted by year ascending (undated last), then album name
};

class MusicLibrary {
public:
    using ProgressCallback = std::function<void(size_t tracksScanned, size_t playlistsFound)>;

    static MusicLibrary Scan(const std::filesystem::path& rootFolder,
                             const ProgressCallback& progress = nullptr,
                             const std::atomic<bool>* cancelFlag = nullptr);

    const std::filesystem::path& RootFolder() const { return m_rootFolder; }
    const std::vector<PlaylistSummary>& Playlists() const { return m_playlists; }
    const std::vector<TrackInfo>& Tracks() const { return m_tracks; }
    const std::vector<LibraryArtist>& Artists() const { return m_artists; }

    // Finds a track by path in the scanned library; returns nullptr if not present.
    const TrackInfo* FindTrackByPath(const std::filesystem::path& path) const;

    // Resolves a track by path: returns cached TrackInfo if in library, else parses metadata from disk.
    TrackInfo ResolveTrack(const std::filesystem::path& path) const;

    // Re-scans only the .m3u8 playlists (fast refresh after creating/saving/deleting a playlist).
    void RefreshPlaylists();

private:
    void BuildHierarchy();

    std::filesystem::path m_rootFolder;
    std::vector<PlaylistSummary> m_playlists;
    std::vector<TrackInfo> m_tracks;
    std::unordered_map<std::string, size_t> m_pathLookup;
    std::vector<LibraryArtist> m_artists;
};

} // namespace musync
