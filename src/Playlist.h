#pragma once

#include "TrackMetadata.h"

#include <filesystem>
#include <string>
#include <vector>

namespace musync {

class MusicLibrary;

struct PlaylistData {
    std::filesystem::path filePath; // Empty for an unsaved new playlist
    std::string name;               // Display name (without .m3u8 extension)
    std::vector<TrackInfo> tracks;

    bool HasFile() const { return !filePath.empty(); }
};

// Loads an .m3u8 playlist from disk, resolving relative paths against the playlist's directory.
bool LoadM3u8Playlist(const std::filesystem::path& filePath,
                      const MusicLibrary* library,
                      PlaylistData& outPlaylist,
                      std::string* errorOut = nullptr);

// Saves a playlist to an .m3u8 file (UTF-8, #EXTM3U + #EXTINF, relative paths when possible).
bool SaveM3u8Playlist(const PlaylistData& playlist,
                      const std::filesystem::path& targetPath,
                      std::string* errorOut = nullptr);

} // namespace musync
