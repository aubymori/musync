#pragma once

#include <filesystem>
#include <string>

namespace musync {

// Resolves the OS default Music directory:
// - Windows: FOLDERID_Music via SHGetKnownFolderPath (fallback: %USERPROFILE%/Music)
// - Linux/BSD: XDG_MUSIC_DIR from user-dirs.dirs if set, else $HOME/Music
// - macOS: $HOME/Music
std::filesystem::path GetDefaultMusicFolder();

// Normalizes a path for case-consistent comparison/lookup across platforms.
// Returns a UTF-8 string key (lowercased on Windows).
std::string MakePathLookupKey(const std::filesystem::path& p);

// Safely converts between UTF-8 std::string and std::filesystem::path.
std::string PathToUtf8(const std::filesystem::path& p);
std::filesystem::path Utf8ToPath(const std::string& utf8);

// Case-insensitive ASCII lowercase helper.
std::string ToLowerAscii(std::string s);

// Natural-ish case-insensitive UTF-8/ASCII comparison for sorting.
bool CaseInsensitiveLess(const std::string& a, const std::string& b);

} // namespace musync
