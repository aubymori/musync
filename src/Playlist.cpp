#include "Playlist.h"
#include "MusicLibrary.h"
#include "PlatformPaths.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace musync {

namespace fs = std::filesystem;

namespace {

std::string TrimLine(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    size_t pos = 0;
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t')) {
        ++pos;
    }
    if (pos > 0) {
        s.erase(0, pos);
    }
    return s;
}

int HexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

std::string PercentDecode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            int hi = HexVal(in[i + 1]);
            int lo = HexVal(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(in[i]);
    }
    return out;
}

fs::path ResolveEntryPath(const std::string& rawLine, const fs::path& playlistDir) {
    std::string entry = rawLine;

    // Handle file:// URIs
    if (entry.rfind("file://", 0) == 0 || entry.rfind("FILE://", 0) == 0) {
        entry = entry.substr(7);
        if (entry.rfind("localhost/", 0) == 0) {
            entry = entry.substr(9);
        }
        entry = PercentDecode(entry);
#ifdef _WIN32
        // file:///C:/Music/song.mp3 -> C:/Music/song.mp3
        if (entry.size() >= 3 && entry[0] == '/' &&
            std::isalpha(static_cast<unsigned char>(entry[1])) && entry[2] == ':') {
            entry.erase(0, 1);
        }
#endif
    }

#ifndef _WIN32
    // On *nix, convert Windows-style backslashes in relative paths to forward slashes
    std::replace(entry.begin(), entry.end(), '\\', '/');
#endif

    fs::path p = Utf8ToPath(entry);
    if (p.is_relative() && !playlistDir.empty()) {
        p = playlistDir / p;
    }

    std::error_code ec;
    fs::path normalized = fs::weakly_canonical(p, ec);
    if (!ec) {
        return normalized;
    }
    return p.lexically_normal();
}

void ParseExtInf(const std::string& line, int& outDuration, std::string& outArtist, std::string& outTitle) {
    // Format: #EXTINF:<seconds>,<display>
    outDuration = 0;
    outArtist.clear();
    outTitle.clear();

    const size_t colon = line.find(':');
    if (colon == std::string::npos) return;

    const size_t comma = line.find(',', colon + 1);
    std::string durStr = (comma == std::string::npos)
                             ? line.substr(colon + 1)
                             : line.substr(colon + 1, comma - colon - 1);
    int d = std::atoi(durStr.c_str());
    if (d > 0) {
        outDuration = d;
    }

    if (comma != std::string::npos && comma + 1 < line.size()) {
        std::string display = TrimLine(line.substr(comma + 1));
        size_t sep = display.find(" - ");
        if (sep != std::string::npos) {
            outArtist = TrimLine(display.substr(0, sep));
            outTitle = TrimLine(display.substr(sep + 3));
        } else {
            outTitle = display;
        }
    }
}

std::string MakePortablePlaylistEntryPath(const fs::path& playlistDir, const fs::path& trackPath) {
    std::error_code ec;
    fs::path pDir = fs::weakly_canonical(playlistDir, ec);
    if (ec) pDir = playlistDir.lexically_normal();

    ec.clear();
    fs::path tPath = fs::weakly_canonical(trackPath, ec);
    if (ec) tPath = trackPath.lexically_normal();

    ec.clear();
    fs::path rel = fs::relative(tPath, pDir, ec);
    fs::path chosen = (!ec && !rel.empty()) ? rel : tPath;

    std::string s = PathToUtf8(chosen);
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

} // namespace

bool LoadM3u8Playlist(const fs::path& filePath,
                      const MusicLibrary* library,
                      PlaylistData& outPlaylist,
                      std::string* errorOut) {
    std::ifstream in(filePath, std::ios::binary);
    if (!in) {
        if (errorOut) {
            *errorOut = "Could not open playlist file: " + PathToUtf8(filePath);
        }
        return false;
    }

    outPlaylist = PlaylistData{};
    outPlaylist.filePath = filePath;
    outPlaylist.name = PathToUtf8(filePath.stem());

    fs::path playlistDir = filePath.parent_path();
    std::string line;
    bool firstLine = true;

    bool hasPendingExtInf = false;
    int pendingDuration = 0;
    std::string pendingArtist;
    std::string pendingTitle;

    while (std::getline(in, line)) {
        if (firstLine && line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        firstLine = false;

        std::string trimmed = TrimLine(std::move(line));
        if (trimmed.empty()) {
            continue;
        }
        if (trimmed[0] == '#') {
            if (trimmed.rfind("#EXTINF:", 0) == 0) {
                ParseExtInf(trimmed, pendingDuration, pendingArtist, pendingTitle);
                hasPendingExtInf = true;
            }
            continue;
        }

        fs::path resolved = ResolveEntryPath(trimmed, playlistDir);
        TrackInfo info = library ? library->ResolveTrack(resolved) : ReadTrackMetadata(resolved);

        if (hasPendingExtInf) {
            std::error_code ec;
            bool existsOnDisk = fs::exists(resolved, ec);
            if (!existsOnDisk) {
                if (!pendingTitle.empty()) info.title = pendingTitle;
                if (!pendingArtist.empty()) info.artist = pendingArtist;
                if (pendingDuration > 0) info.durationSeconds = pendingDuration;
            } else {
                if (info.durationSeconds <= 0 && pendingDuration > 0) {
                    info.durationSeconds = pendingDuration;
                }
            }
            hasPendingExtInf = false;
        }

        outPlaylist.tracks.push_back(std::move(info));
    }

    return true;
}

bool SaveM3u8Playlist(const PlaylistData& playlist,
                      const fs::path& targetPath,
                      std::string* errorOut) {
    std::error_code ec;
    fs::path parentDir = targetPath.parent_path();
    if (!parentDir.empty() && !fs::exists(parentDir, ec)) {
        fs::create_directories(parentDir, ec);
        if (ec) {
            if (errorOut) {
                *errorOut = "Could not create directory: " + PathToUtf8(parentDir);
            }
            return false;
        }
    }

    std::ofstream out(targetPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (errorOut) {
            *errorOut = "Could not write playlist file: " + PathToUtf8(targetPath);
        }
        return false;
    }

    out << "#EXTM3U\n";
    for (const auto& track : playlist.tracks) {
        int dur = track.durationSeconds > 0 ? track.durationSeconds : -1;
        std::string display;
        if (!track.artist.empty()) {
            display = track.artist + " - " + track.EffectiveTitle();
        } else if (!track.albumArtist.empty()) {
            display = track.albumArtist + " - " + track.EffectiveTitle();
        } else {
            display = track.EffectiveTitle();
        }
        out << "#EXTINF:" << dur << "," << display << "\n";
        out << MakePortablePlaylistEntryPath(parentDir, track.filePath) << "\n";
    }

    out.flush();
    if (!out) {
        if (errorOut) {
            *errorOut = "Error flushing playlist file: " + PathToUtf8(targetPath);
        }
        return false;
    }
    return true;
}

} // namespace musync
