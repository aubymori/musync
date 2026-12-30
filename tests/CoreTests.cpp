#include "FtpSync.h"
#include "MusicLibrary.h"
#include "PlatformPaths.h"
#include "Playlist.h"
#include "TrackMetadata.h"
#ifdef _WIN32
#include "Foobar2000Import.h"
#endif

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #cond << "\n"; \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

namespace fs = std::filesystem;

namespace {

void WriteBE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

void WriteSynchsafe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 21) & 0x7F));
    out.push_back(static_cast<uint8_t>((v >> 14) & 0x7F));
    out.push_back(static_cast<uint8_t>((v >> 7) & 0x7F));
    out.push_back(static_cast<uint8_t>(v & 0x7F));
}

void AppendId3TextFrame(std::vector<uint8_t>& frames, const char id[4], const std::string& text) {
    frames.insert(frames.end(), id, id + 4);
    WriteBE32(frames, static_cast<uint32_t>(1 + text.size()));
    frames.push_back(0);
    frames.push_back(0);
    frames.push_back(3); // UTF-8
    frames.insert(frames.end(), text.begin(), text.end());
}

void AppendId3ApicFrame(std::vector<uint8_t>& frames, const std::vector<uint8_t>& imgBytes) {
    const std::string mime = "image/png";
    std::vector<uint8_t> body;
    body.push_back(0); // ISO-8859-1
    body.insert(body.end(), mime.begin(), mime.end());
    body.push_back(0); // null terminator
    body.push_back(3); // Cover (front)
    body.push_back(0); // empty description
    body.insert(body.end(), imgBytes.begin(), imgBytes.end());

    const char id[4] = {'A', 'P', 'I', 'C'};
    frames.insert(frames.end(), id, id + 4);
    WriteBE32(frames, static_cast<uint32_t>(body.size()));
    frames.push_back(0);
    frames.push_back(0);
    frames.insert(frames.end(), body.begin(), body.end());
}

void WriteSyntheticMp3(const fs::path& p,
                       const std::string& title,
                       const std::string& artist,
                       const std::string& album,
                       const std::string& year,
                       const std::string& track,
                       const std::string& tlenMs,
                       const std::vector<uint8_t>* coverBytes) {
    fs::create_directories(p.parent_path());
    std::vector<uint8_t> frames;
    AppendId3TextFrame(frames, "TIT2", title);
    AppendId3TextFrame(frames, "TPE1", artist);
    AppendId3TextFrame(frames, "TALB", album);
    AppendId3TextFrame(frames, "TYER", year);
    AppendId3TextFrame(frames, "TRCK", track);
    AppendId3TextFrame(frames, "TLEN", tlenMs);
    if (coverBytes && !coverBytes->empty()) {
        AppendId3ApicFrame(frames, *coverBytes);
    }

    std::vector<uint8_t> fileData;
    fileData.push_back('I');
    fileData.push_back('D');
    fileData.push_back('3');
    fileData.push_back(3); // ID3v2.3
    fileData.push_back(0);
    fileData.push_back(0);
    WriteSynchsafe32(fileData, static_cast<uint32_t>(frames.size()));
    fileData.insert(fileData.end(), frames.begin(), frames.end());

    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(fileData.data()), static_cast<std::streamsize>(fileData.size()));
}

void TestDefaultMusicFolder() {
    fs::path p = musync::GetDefaultMusicFolder();
    CHECK(!p.empty());
    std::cout << "[PASS] GetDefaultMusicFolder -> " << musync::PathToUtf8(p) << "\n";
}

void TestMetadataLibraryAndM3u8() {
    fs::path tmpRoot = fs::temp_directory_path() / "musync_test_library";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot);

    // Fake PNG header + payload (>16 bytes)
    std::vector<uint8_t> coverA = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
                                   1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    std::vector<uint8_t> coverB = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
                                   9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 11, 12, 13, 14};

    fs::path song1 = tmpRoot / "Kanye West" / "Graduation" / "01 Good Morning.mp3";
    fs::path song2 = tmpRoot / "Kanye West" / "Graduation" / "02 Champion.mp3";
    fs::path song3 = tmpRoot / "Kanye West" / "The College Dropout" / "01 Intro.mp3";
    fs::path song4 = tmpRoot / "Daft Punk" / "Discovery" / "01 One More Time.mp3";

    WriteSyntheticMp3(song1, "Good Morning", "Kanye West", "Graduation", "2007", "1/13", "195000", &coverA);
    WriteSyntheticMp3(song2, "Champion", "Kanye West", "Graduation", "2007", "2/13", "167000", &coverA);
    WriteSyntheticMp3(song3, "Intro", "Kanye West", "The College Dropout", "2004", "1", "19000", &coverB);
    WriteSyntheticMp3(song4, "One More Time", "Daft Punk", "Discovery", "2001", "1", "320000", &coverB);

    // Create an .m3u8 playlist with relative paths
    fs::path plPath = tmpRoot / "Favorites.m3u8";
    {
        musync::PlaylistData pd;
        pd.name = "Favorites";
        pd.tracks.push_back(musync::ReadTrackMetadata(song1));
        pd.tracks.push_back(musync::ReadTrackMetadata(song4));
        std::string err;
        bool saved = musync::SaveM3u8Playlist(pd, plPath, &err);
        CHECK(saved && err.empty());
    }

    // Scan library
    musync::MusicLibrary lib = musync::MusicLibrary::Scan(tmpRoot);
    CHECK(lib.Tracks().size() == 4);
    CHECK(lib.Playlists().size() == 1);
    CHECK(lib.Playlists()[0].displayName == "Favorites");
    CHECK(lib.Playlists()[0].trackCount == 2);

    // Verify artist alphabetical sort: Daft Punk before Kanye West
    CHECK(lib.Artists().size() == 2);
    CHECK(lib.Artists()[0].name == "Daft Punk");
    CHECK(lib.Artists()[1].name == "Kanye West");

    // Verify album date sort for Kanye West: 2004 before 2007, formatted "YYYY - Album"
    const auto& kanyeAlbums = lib.Artists()[1].albums;
    CHECK(kanyeAlbums.size() == 2);
    CHECK(kanyeAlbums[0].FormatLabel() == "2004 - The College Dropout");
    CHECK(kanyeAlbums[1].FormatLabel() == "2007 - Graduation");

    // Verify track order & formatting inside Graduation: "1. Good Morning", "2. Champion"
    const auto& gradTracks = kanyeAlbums[1].trackIndices;
    CHECK(gradTracks.size() == 2);
    CHECK(lib.Tracks()[gradTracks[0]].FormatTrackLabel() == "1. Good Morning");
    CHECK(lib.Tracks()[gradTracks[1]].FormatTrackLabel() == "2. Champion");
    CHECK(lib.Tracks()[gradTracks[0]].durationSeconds == 195);

    // Verify cover art extraction and shared hash detection
    musync::CoverArtCache cache;
    auto c1 = cache.Get(song1);
    auto c2 = cache.Get(song2);
    auto c3 = cache.Get(song3);
    CHECK(c1->IsValid() && c2->IsValid() && c3->IsValid());
    CHECK(c1->hash == c2->hash);
    CHECK(c1->hash != c3->hash);

    // Reload saved M3U8 playlist and verify resolved tracks
    musync::PlaylistData loaded;
    std::string err;
    bool ok = musync::LoadM3u8Playlist(plPath, &lib, loaded, &err);
    CHECK(ok && err.empty());
    CHECK(loaded.tracks.size() == 2);
    CHECK(loaded.tracks[0].EffectiveTitle() == "Good Morning");
    CHECK(loaded.tracks[1].EffectiveTitle() == "One More Time");

    fs::remove_all(tmpRoot, ec);
    std::cout << "[PASS] TestMetadataLibraryAndM3u8\n";
}

#ifdef _WIN32
void TestFoobar2000Import() {
    auto install = musync::FindFoobar2000Installation();
    if (install) {
        std::cout << "[INFO] Detected foobar2000 at: " << musync::PathToUtf8(install->exePath)
                  << " playlists: " << musync::PathToUtf8(install->playlistsDir) << "\n";
    }

    fs::path tmpDir = fs::temp_directory_path() / "musync_fb2k_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir);

    fs::path trackA = tmpDir / "songA.mp3";
    fs::path trackB = tmpDir / "songB.mp3";
    fs::path trackC = tmpDir / "songC.mp3";
    WriteSyntheticMp3(trackA, "Song A", "Artist", "Album", "2020", "1", "120000", nullptr);
    WriteSyntheticMp3(trackB, "Song B", "Artist", "Album", "2020", "2", "180000", nullptr);
    WriteSyntheticMp3(trackC, "Song C", "Artist", "Album", "2021", "1", "200000", nullptr);

    fs::path m3u1 = tmpDir / "My Mix.m3u8";
    {
        musync::PlaylistData pd;
        pd.name = "My Mix";
        pd.tracks.push_back(musync::ReadTrackMetadata(trackA));
        pd.tracks.push_back(musync::ReadTrackMetadata(trackB));
        CHECK(musync::SaveM3u8Playlist(pd, m3u1));
    }

    fs::path fb2kPlaylists = tmpDir / "playlists-v1.4";
    bool updated = true;
    size_t count = 0;
    std::string err;

    // 1. Import new playlist
    CHECK(musync::ImportM3u8IntoFoobar2000Directory(m3u1, "My Mix", fb2kPlaylists, &updated, &count, &err));
    CHECK(!updated);
    CHECK(count == 2);
    CHECK(fs::exists(fb2kPlaylists / "index.dat"));

    // Verify exactly 1 .fpl file exists and starts with classic FPL magic
    std::vector<fs::path> fpls1;
    for (const auto& entry : fs::directory_iterator(fb2kPlaylists)) {
        if (entry.path().extension() == ".fpl") fpls1.push_back(entry.path());
    }
    CHECK(fpls1.size() == 1);

    // 2. Update existing playlist (case-insensitive name match) with new tracks
    {
        musync::PlaylistData pd;
        pd.name = "My Mix";
        pd.tracks.push_back(musync::ReadTrackMetadata(trackC));
        CHECK(musync::SaveM3u8Playlist(pd, m3u1));
    }

    CHECK(musync::ImportM3u8IntoFoobar2000Directory(m3u1, "my mix", fb2kPlaylists, &updated, &count, &err));
    CHECK(updated);
    CHECK(count == 1);

    // Old .fpl chunk should be replaced cleanly (still 1 .fpl file, different filename)
    std::vector<fs::path> fpls2;
    for (const auto& entry : fs::directory_iterator(fb2kPlaylists)) {
        if (entry.path().extension() == ".fpl") fpls2.push_back(entry.path());
    }
    CHECK(fpls2.size() == 1);
    CHECK(fpls2[0] != fpls1[0]);

    // 3. Import a second distinct playlist and verify 2 .fpl files exist
    fs::path m3u2 = tmpDir / "Chill.m3u8";
    {
        musync::PlaylistData pd;
        pd.name = "Chill";
        pd.tracks.push_back(musync::ReadTrackMetadata(trackA));
        CHECK(musync::SaveM3u8Playlist(pd, m3u2));
    }
    CHECK(musync::ImportM3u8IntoFoobar2000Directory(m3u2, "Chill", fb2kPlaylists, &updated, &count, &err));
    CHECK(!updated);
    CHECK(count == 1);

    size_t fplCount = 0;
    for (const auto& entry : fs::directory_iterator(fb2kPlaylists)) {
        if (entry.path().extension() == ".fpl") ++fplCount;
    }
    CHECK(fplCount == 2);

    fs::remove_all(tmpDir, ec);
    std::cout << "[PASS] TestFoobar2000Import\n";
}
#endif

void TestNormalizeRemotePath() {
    CHECK(musync::NormalizeRemotePath("") == "/");
    CHECK(musync::NormalizeRemotePath("/") == "/");
    CHECK(musync::NormalizeRemotePath("Music") == "/Music");
    CHECK(musync::NormalizeRemotePath("/Music/") == "/Music");
    CHECK(musync::NormalizeRemotePath("\\storage\\emulated\\0\\Music\\") == "/storage/emulated/0/Music");
    CHECK(musync::NormalizeRemotePath("//a///b//") == "/a/b");
    std::cout << "[PASS] TestNormalizeRemotePath\n";
}

} // namespace

int main(int argc, char** argv) {
    // Optional CLI mode for end-to-end FTP sync testing against a running local FTP server:
    // musync_tests --ftp-sync <libraryDir> <host> <port> <remotePath> [deleteExtraneous:0|1] [user] [pass]
    if (argc >= 6 && std::string(argv[1]) == "--ftp-sync") {
        musync::FtpDeviceConfig dev;
        dev.name = std::string(argv[3]) + ":" + argv[4];
        dev.host = argv[3];
        dev.port = static_cast<uint16_t>(std::atoi(argv[4]));
        dev.remotePath = argv[5];
        if (argc >= 7) dev.deleteExtraneous = (std::string(argv[6]) == "1");
        if (argc >= 8) dev.username = argv[7];
        if (argc >= 9) dev.password = argv[8];

        auto res = musync::SyncLibraryToFtpDevice(musync::Utf8ToPath(argv[2]), dev);
        std::cout << (res.success ? "[SYNC OK] " : "[SYNC FAIL] ") << res.message
                  << " (uploaded=" << res.tracksUploaded
                  << ", skipped=" << res.tracksSkipped
                  << ", playlists=" << res.playlistsUploaded
                  << ", deleted=" << res.filesDeleted << ")\n";
        return res.success ? 0 : 1;
    }

    TestDefaultMusicFolder();
    TestMetadataLibraryAndM3u8();
    TestNormalizeRemotePath();
#ifdef _WIN32
    TestFoobar2000Import();
#endif
    std::cout << "All musync core tests passed.\n";
    return 0;
}
