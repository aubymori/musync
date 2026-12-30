#include "MusicLibrary.h"
#include "PlatformPaths.h"

#include <algorithm>
#include <fstream>
#include <map>

namespace musync {

namespace fs = std::filesystem;

namespace {

bool IsM3u8File(const fs::path& p) {
    return ToLowerAscii(PathToUtf8(p.extension())) == ".m3u8";
}

size_t QuickCountM3u8Tracks(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return 0;
    size_t count = 0;
    std::string line;
    bool first = true;
    while (std::getline(in, line)) {
        if (first && line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        first = false;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.pop_back();
        }
        size_t s = line.find_first_not_of(" \t");
        if (s == std::string::npos || line[s] == '#') {
            continue;
        }
        ++count;
    }
    return count;
}

std::string MakePlaylistDisplayName(const fs::path& root, const fs::path& playlistFile) {
    std::error_code ec;
    fs::path rel = fs::relative(playlistFile, root, ec);
    if (ec || rel.empty()) {
        return PathToUtf8(playlistFile.stem());
    }
    rel.replace_extension();
    std::string name = PathToUtf8(rel);
    std::replace(name.begin(), name.end(), '\\', '/');
    return name;
}

} // namespace

std::string LibraryAlbum::FormatLabel() const {
    if (year > 0) {
        return std::to_string(year) + " - " + name;
    }
    return name;
}

MusicLibrary MusicLibrary::Scan(const fs::path& rootFolder,
                                const ProgressCallback& progress,
                                const std::atomic<bool>* cancelFlag) {
    MusicLibrary lib;
    lib.m_rootFolder = rootFolder;

    std::error_code ec;
    if (rootFolder.empty() || !fs::exists(rootFolder, ec) || !fs::is_directory(rootFolder, ec)) {
        return lib;
    }

    auto opts = fs::directory_options::skip_permission_denied;
    fs::recursive_directory_iterator it(rootFolder, opts, ec);
    fs::recursive_directory_iterator end;

    size_t lastReport = 0;
    while (!ec && it != end) {
        if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
            return lib;
        }

        const auto& entry = *it;
        std::error_code entryEc;
        if (entry.is_regular_file(entryEc)) {
            const fs::path& p = entry.path();
            if (IsM3u8File(p)) {
                PlaylistSummary ps;
                ps.filePath = p;
                ps.displayName = MakePlaylistDisplayName(rootFolder, p);
                ps.trackCount = QuickCountM3u8Tracks(p);
                lib.m_playlists.push_back(std::move(ps));
            } else if (IsAudioFile(p)) {
                TrackInfo info = ReadTrackMetadata(p);
                size_t idx = lib.m_tracks.size();
                lib.m_pathLookup[MakePathLookupKey(p)] = idx;
                lib.m_tracks.push_back(std::move(info));

                if (progress && (lib.m_tracks.size() - lastReport >= 25)) {
                    lastReport = lib.m_tracks.size();
                    progress(lib.m_tracks.size(), lib.m_playlists.size());
                }
            }
        }

        it.increment(ec);
        if (ec) {
            ec.clear();
        }
    }

    if (progress) {
        progress(lib.m_tracks.size(), lib.m_playlists.size());
    }

    std::sort(lib.m_playlists.begin(), lib.m_playlists.end(),
              [](const PlaylistSummary& a, const PlaylistSummary& b) {
                  return CaseInsensitiveLess(a.displayName, b.displayName);
              });

    lib.BuildHierarchy();
    return lib;
}

void MusicLibrary::RefreshPlaylists() {
    m_playlists.clear();
    std::error_code ec;
    if (m_rootFolder.empty() || !fs::exists(m_rootFolder, ec) || !fs::is_directory(m_rootFolder, ec)) {
        return;
    }

    auto opts = fs::directory_options::skip_permission_denied;
    fs::recursive_directory_iterator it(m_rootFolder, opts, ec);
    fs::recursive_directory_iterator end;
    while (!ec && it != end) {
        std::error_code entryEc;
        if (it->is_regular_file(entryEc) && IsM3u8File(it->path())) {
            PlaylistSummary ps;
            ps.filePath = it->path();
            ps.displayName = MakePlaylistDisplayName(m_rootFolder, it->path());
            ps.trackCount = QuickCountM3u8Tracks(it->path());
            m_playlists.push_back(std::move(ps));
        }
        it.increment(ec);
        if (ec) {
            ec.clear();
        }
    }

    std::sort(m_playlists.begin(), m_playlists.end(),
              [](const PlaylistSummary& a, const PlaylistSummary& b) {
                  return CaseInsensitiveLess(a.displayName, b.displayName);
              });
}

void MusicLibrary::BuildHierarchy() {
    m_artists.clear();

    // Group by case-insensitive artist key -> case-insensitive album key
    struct AlbumGroup {
        std::string displayName;
        int year = 0;
        std::vector<size_t> tracks;
    };
    struct ArtistGroup {
        std::string displayName;
        std::unordered_map<std::string, AlbumGroup> albums;
    };

    std::unordered_map<std::string, ArtistGroup> artistMap;

    for (size_t i = 0; i < m_tracks.size(); ++i) {
        const TrackInfo& tr = m_tracks[i];
        std::string artistName = tr.LibraryArtist();
        std::string artistKey = ToLowerAscii(artistName);
        std::string albumName = tr.EffectiveAlbum();
        std::string albumKey = ToLowerAscii(albumName);

        auto& ag = artistMap[artistKey];
        if (ag.displayName.empty()) {
            ag.displayName = artistName;
        }
        auto& albg = ag.albums[albumKey];
        if (albg.displayName.empty()) {
            albg.displayName = albumName;
        }
        if (tr.year > 0 && (albg.year == 0 || tr.year < albg.year)) {
            albg.year = tr.year;
        }
        albg.tracks.push_back(i);
    }

    m_artists.reserve(artistMap.size());
    for (auto& [akey, ag] : artistMap) {
        LibraryArtist artist;
        artist.name = std::move(ag.displayName);
        artist.albums.reserve(ag.albums.size());

        for (auto& [albkey, albg] : ag.albums) {
            LibraryAlbum alb;
            alb.name = std::move(albg.displayName);
            alb.year = albg.year;
            alb.trackIndices = std::move(albg.tracks);

            // Sort tracks by disc number, then track number (unknown 0 goes after numbered), then title
            std::sort(alb.trackIndices.begin(), alb.trackIndices.end(),
                      [&](size_t ia, size_t ib) {
                          const TrackInfo& a = m_tracks[ia];
                          const TrackInfo& b = m_tracks[ib];
                          int da = a.discNumber > 0 ? a.discNumber : 0;
                          int db = b.discNumber > 0 ? b.discNumber : 0;
                          if (da != db) return da < db;
                          int ta = a.trackNumber > 0 ? a.trackNumber : 999999;
                          int tb = b.trackNumber > 0 ? b.trackNumber : 999999;
                          if (ta != tb) return ta < tb;
                          return CaseInsensitiveLess(a.EffectiveTitle(), b.EffectiveTitle());
                      });

            artist.albums.push_back(std::move(alb));
        }

        // Sort albums by date/year ascending (undated albums sorted after dated ones), then name
        std::sort(artist.albums.begin(), artist.albums.end(),
                  [](const LibraryAlbum& a, const LibraryAlbum& b) {
                      bool aHasYear = a.year > 0;
                      bool bHasYear = b.year > 0;
                      if (aHasYear != bHasYear) return aHasYear; // dated before undated
                      if (a.year != b.year) return a.year < b.year;
                      return CaseInsensitiveLess(a.name, b.name);
                  });

        m_artists.push_back(std::move(artist));
    }

    // Sort artists alphabetically (case-insensitive)
    std::sort(m_artists.begin(), m_artists.end(),
              [](const LibraryArtist& a, const LibraryArtist& b) {
                  return CaseInsensitiveLess(a.name, b.name);
              });
}

const TrackInfo* MusicLibrary::FindTrackByPath(const fs::path& path) const {
    auto it = m_pathLookup.find(MakePathLookupKey(path));
    if (it == m_pathLookup.end()) {
        return nullptr;
    }
    return &m_tracks[it->second];
}

TrackInfo MusicLibrary::ResolveTrack(const fs::path& path) const {
    if (const TrackInfo* cached = FindTrackByPath(path)) {
        return *cached;
    }
    return ReadTrackMetadata(path);
}

} // namespace musync
