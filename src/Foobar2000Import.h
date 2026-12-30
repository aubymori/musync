#pragma once

#ifdef _WIN32

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace musync {

struct Foobar2000Install {
    std::filesystem::path exePath;
    std::filesystem::path profileDir;
    std::filesystem::path playlistsDir;
    bool isV2 = false;
};

struct Foobar2000ImportResult {
    bool success = false;
    bool updatedExisting = false;
    std::string playlistName;
    size_t trackCount = 0;
    std::string message;
};

// Detects an installed foobar2000 instance and resolves its profile & playlists folder.
std::optional<Foobar2000Install> FindFoobar2000Installation();

// Returns true if a foobar2000 instance matching the installation is currently running.
bool IsFoobar2000Running();

// Writes a foobar2000 .fpl binary playlist file containing the given track paths.
bool WriteFoobar2000FplFile(const std::filesystem::path& fplPath,
                            const std::vector<std::filesystem::path>& trackPaths,
                            std::string* errorOut = nullptr);

// Imports (or updates by name) an .m3u8 playlist directly into a foobar2000 playlists-v1.4/v2.0 directory.
bool ImportM3u8IntoFoobar2000Directory(const std::filesystem::path& m3u8Path,
                                       const std::string& playlistName,
                                       const std::filesystem::path& playlistsDir,
                                       bool* updatedExistingOut = nullptr,
                                       size_t* trackCountOut = nullptr,
                                       std::string* errorOut = nullptr);

// High-level Windows-only import of an .m3u8 playlist into foobar2000's playlist library.
Foobar2000ImportResult ImportM3u8ToFoobar2000(const std::filesystem::path& m3u8Path,
                                              const std::string& playlistName);

} // namespace musync

#endif // _WIN32
