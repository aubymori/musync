#ifdef _WIN32

#include "Foobar2000Import.h"
#include "PlatformPaths.h"
#include "Playlist.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unordered_set>

#pragma comment(lib, "version.lib")

namespace musync {

namespace fs = std::filesystem;

namespace {

// Magic GUIDs verified from foobar2000.exe (sub_4C7B08, sub_4C7CBA, sub_4569B0)
constexpr std::array<uint8_t, 16> kIndexDatV14Magic = {
    0x35, 0x47, 0x5E, 0x2A, 0x60, 0x1B, 0x4B, 0x4B,
    0x82, 0x57, 0x5C, 0x8E, 0x61, 0x26, 0xFD, 0xF6
};

constexpr std::array<uint8_t, 16> kFplClassicMagic = {
    0xE1, 0xA0, 0x9C, 0x91, 0xF8, 0x3C, 0x77, 0x42,
    0x85, 0x2C, 0x3B, 0xCC, 0x14, 0x01, 0xD3, 0xF2
};

// foobar2000 hidden IPC window class (verified from sub_4A215E)
constexpr const wchar_t* kFoobarIpcWindowClass = L"{75D55AF6-03A2-457a-9933-D4EC2CB25684}";

// foobar2000 splits playlists with > 8000 items into multiple .fpl chunks (sub_4C9128)
constexpr size_t kMaxTracksPerChunk = 8000;

using ChunkId = std::array<uint8_t, 16>;

struct IndexEntry {
    std::string name;
    uint32_t focusedIndex = 0xFFFFFFFFu;
    std::vector<uint8_t> properties;
    std::vector<ChunkId> chunks;
};

struct IndexDatFile {
    uint32_t activePlaylist = 0xFFFFFFFFu;
    std::vector<IndexEntry> entries;
};

std::string ChunkIdToHex(const ChunkId& id) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(32);
    for (uint8_t b : id) {
        out.push_back(kHex[(b >> 4) & 0x0F]);
        out.push_back(kHex[b & 0x0F]);
    }
    return out;
}

bool GenerateRandomChunkId(ChunkId& outId) {
    GUID g{};
    if (FAILED(CoCreateGuid(&g))) {
        return false;
    }
    std::memcpy(outId.data(), &g, 16);
    return true;
}

bool ReadExact(std::istream& in, void* dst, size_t n) {
    if (n == 0) return true;
    in.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(n));
    return in.good() && static_cast<size_t>(in.gcount()) == n;
}

bool ReadU32(std::istream& in, uint32_t& v) {
    uint8_t b[4];
    if (!ReadExact(in, b, 4)) return false;
    v = static_cast<uint32_t>(b[0]) |
        (static_cast<uint32_t>(b[1]) << 8) |
        (static_cast<uint32_t>(b[2]) << 16) |
        (static_cast<uint32_t>(b[3]) << 24);
    return true;
}

void WriteU32(std::ostream& out, uint32_t v) {
    uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xFF),
        static_cast<uint8_t>((v >> 8) & 0xFF),
        static_cast<uint8_t>((v >> 16) & 0xFF),
        static_cast<uint8_t>((v >> 24) & 0xFF)
    };
    out.write(reinterpret_cast<const char*>(b), 4);
}

bool ReadIndexDat(const fs::path& indexPath, IndexDatFile& outIndex, std::string* errorOut) {
    std::ifstream in(indexPath, std::ios::binary);
    if (!in) {
        if (errorOut) *errorOut = "Could not open foobar2000 index.dat: " + PathToUtf8(indexPath);
        return false;
    }

    std::array<uint8_t, 16> magic{};
    if (!ReadExact(in, magic.data(), magic.size()) || magic != kIndexDatV14Magic) {
        if (errorOut) *errorOut = "Unsupported or corrupted foobar2000 index.dat header.";
        return false;
    }

    uint32_t count = 0;
    if (!ReadU32(in, count) || count > 100000u) {
        if (errorOut) *errorOut = "Invalid playlist count in foobar2000 index.dat.";
        return false;
    }

    outIndex = IndexDatFile{};
    if (!ReadU32(in, outIndex.activePlaylist)) {
        if (errorOut) *errorOut = "Truncated foobar2000 index.dat header.";
        return false;
    }

    outIndex.entries.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        IndexEntry entry;

        uint32_t nameLen = 0;
        if (!ReadU32(in, nameLen) || nameLen > 1024u * 1024u) {
            if (errorOut) *errorOut = "Invalid playlist name length in foobar2000 index.dat.";
            return false;
        }
        entry.name.resize(nameLen);
        if (!ReadExact(in, entry.name.data(), nameLen)) {
            if (errorOut) *errorOut = "Truncated playlist name in foobar2000 index.dat.";
            return false;
        }

        if (!ReadU32(in, entry.focusedIndex)) {
            if (errorOut) *errorOut = "Truncated playlist focus index in foobar2000 index.dat.";
            return false;
        }

        uint32_t propLen = 0;
        if (!ReadU32(in, propLen) || propLen > 64u * 1024u * 1024u) {
            if (errorOut) *errorOut = "Invalid playlist properties length in foobar2000 index.dat.";
            return false;
        }
        entry.properties.resize(propLen);
        if (!ReadExact(in, entry.properties.data(), propLen)) {
            if (errorOut) *errorOut = "Truncated playlist properties in foobar2000 index.dat.";
            return false;
        }

        uint32_t chunkCount = 0;
        if (!ReadU32(in, chunkCount) || chunkCount > 100000u) {
            if (errorOut) *errorOut = "Invalid playlist chunk count in foobar2000 index.dat.";
            return false;
        }
        entry.chunks.resize(chunkCount);
        if (chunkCount > 0 && !ReadExact(in, entry.chunks.data(), static_cast<size_t>(chunkCount) * 16)) {
            if (errorOut) *errorOut = "Truncated playlist chunk IDs in foobar2000 index.dat.";
            return false;
        }

        outIndex.entries.push_back(std::move(entry));
    }

    return true;
}

bool WriteIndexDatAtomic(const fs::path& indexPath, const IndexDatFile& idx, std::string* errorOut) {
    fs::path tmpPath = indexPath;
    tmpPath += L".musync.tmp";

    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (errorOut) *errorOut = "Could not create temporary index.dat file.";
            return false;
        }

        out.write(reinterpret_cast<const char*>(kIndexDatV14Magic.data()), kIndexDatV14Magic.size());
        WriteU32(out, static_cast<uint32_t>(idx.entries.size()));
        WriteU32(out, idx.activePlaylist);

        for (const auto& entry : idx.entries) {
            WriteU32(out, static_cast<uint32_t>(entry.name.size()));
            if (!entry.name.empty()) {
                out.write(entry.name.data(), static_cast<std::streamsize>(entry.name.size()));
            }
            WriteU32(out, entry.focusedIndex);
            WriteU32(out, static_cast<uint32_t>(entry.properties.size()));
            if (!entry.properties.empty()) {
                out.write(reinterpret_cast<const char*>(entry.properties.data()),
                          static_cast<std::streamsize>(entry.properties.size()));
            }
            WriteU32(out, static_cast<uint32_t>(entry.chunks.size()));
            if (!entry.chunks.empty()) {
                out.write(reinterpret_cast<const char*>(entry.chunks.data()),
                          static_cast<std::streamsize>(entry.chunks.size() * 16));
            }
        }

        out.flush();
        if (!out) {
            if (errorOut) *errorOut = "Error writing temporary foobar2000 index.dat.";
            return false;
        }
    }

    if (!MoveFileExW(tmpPath.c_str(), indexPath.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DWORD err = GetLastError();
        std::error_code ec;
        fs::remove(tmpPath, ec);
        if (errorOut) {
            *errorOut = "Failed to replace foobar2000 index.dat (Win32 error " + std::to_string(err) + ").";
        }
        return false;
    }

    return true;
}

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
}

bool Utf8EqualsIgnoreCase(const std::string& a, const std::string& b) {
    std::wstring wa = Utf8ToWide(a);
    std::wstring wb = Utf8ToWide(b);
    return CompareStringOrdinal(wa.c_str(), static_cast<int>(wa.size()),
                                wb.c_str(), static_cast<int>(wb.size()),
                                TRUE) == CSTR_EQUAL;
}

std::optional<std::wstring> ReadRegString(HKEY root, const wchar_t* subKey, const wchar_t* valueName, REGSAM extraFlags = 0) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subKey, 0, KEY_READ | extraFlags, &hKey) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    DWORD type = 0;
    DWORD byteSize = 0;
    LONG rc = RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &byteSize);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || byteSize < sizeof(wchar_t)) {
        RegCloseKey(hKey);
        return std::nullopt;
    }
    std::wstring buf(byteSize / sizeof(wchar_t), L'\0');
    rc = RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &byteSize);
    RegCloseKey(hKey);
    if (rc != ERROR_SUCCESS) {
        return std::nullopt;
    }
    while (!buf.empty() && buf.back() == L'\0') {
        buf.pop_back();
    }
    if (buf.empty()) return std::nullopt;
    return buf;
}

fs::path ExtractExePathFromCommand(const std::wstring& cmd) {
    size_t start = cmd.find_first_not_of(L" \t");
    if (start == std::wstring::npos) return {};
    if (cmd[start] == L'"') {
        size_t end = cmd.find(L'"', start + 1);
        if (end != std::wstring::npos && end > start + 1) {
            return fs::path(cmd.substr(start + 1, end - start - 1));
        }
    }
    size_t end = cmd.find_first_of(L" \t", start);
    return fs::path(end == std::wstring::npos ? cmd.substr(start) : cmd.substr(start, end - start));
}

int GetExeMajorVersion(const fs::path& exePath) {
    DWORD handle = 0;
    DWORD sz = GetFileVersionInfoSizeW(exePath.c_str(), &handle);
    if (sz == 0) return 0;
    std::vector<uint8_t> buf(sz);
    if (!GetFileVersionInfoW(exePath.c_str(), 0, sz, buf.data())) return 0;
    VS_FIXEDFILEINFO* ffi = nullptr;
    UINT ffiLen = 0;
    if (VerQueryValueW(buf.data(), L"\\", reinterpret_cast<LPVOID*>(&ffi), &ffiLen) && ffi) {
        return static_cast<int>(HIWORD(ffi->dwProductVersionMS));
    }
    return 0;
}

fs::path GetRoamingAppData() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) {
        fs::path p(raw);
        CoTaskMemFree(raw);
        return p;
    }
    if (raw) CoTaskMemFree(raw);
    if (const char* appData = std::getenv("APPDATA"); appData && *appData) {
        return Utf8ToPath(appData);
    }
    return {};
}

} // namespace

std::optional<Foobar2000Install> FindFoobar2000Installation() {
    std::vector<fs::path> candidateExes;

    auto addInstallDir = [&](const std::optional<std::wstring>& dirOpt) {
        if (dirOpt && !dirOpt->empty()) {
            candidateExes.push_back(fs::path(*dirOpt) / L"foobar2000.exe");
        }
    };
    auto addCommand = [&](const std::optional<std::wstring>& cmdOpt) {
        if (cmdOpt && !cmdOpt->empty()) {
            fs::path p = ExtractExePathFromCommand(*cmdOpt);
            if (!p.empty()) candidateExes.push_back(std::move(p));
        }
    };

    // 1. Uninstall registry entries (both 32-bit WOW6432Node and native 64-bit)
    addInstallDir(ReadRegString(HKEY_LOCAL_MACHINE,
                                L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\foobar2000",
                                L"InstallLocation", KEY_WOW64_32KEY));
    addInstallDir(ReadRegString(HKEY_LOCAL_MACHINE,
                                L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\foobar2000",
                                L"InstallLocation", KEY_WOW64_64KEY));
    addInstallDir(ReadRegString(HKEY_CURRENT_USER,
                                L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\foobar2000",
                                L"InstallLocation"));

    // 2. Shell association / Applications registry entries
    addCommand(ReadRegString(HKEY_LOCAL_MACHINE,
                             L"SOFTWARE\\Classes\\Applications\\foobar2000.exe\\shell\\open\\command",
                             nullptr));
    addCommand(ReadRegString(HKEY_LOCAL_MACHINE,
                             L"SOFTWARE\\Classes\\foobar2000.M3U8\\shell\\open\\command",
                             nullptr));

    // 3. Standard default installation folders
    candidateExes.push_back(fs::path(L"C:\\Program Files (x86)\\foobar2000\\foobar2000.exe"));
    candidateExes.push_back(fs::path(L"C:\\Program Files\\foobar2000\\foobar2000.exe"));

    fs::path foundExe;
    std::error_code ec;
    for (const auto& candidate : candidateExes) {
        if (!candidate.empty() && fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec)) {
            foundExe = candidate;
            break;
        }
    }

    if (foundExe.empty()) {
        return std::nullopt;
    }

    Foobar2000Install info;
    info.exePath = foundExe;
    const fs::path installDir = foundExe.parent_path();
    const int majorVer = GetExeMajorVersion(foundExe);
    info.isV2 = (majorVer >= 2);

    // Resolve profile directory matching foobar2000's own startup logic (sub_489AB4 / sub_489938)
    const bool portableFlag = fs::exists(installDir / L"portable_mode_enabled", ec);
    const bool userProfilesFlag = !portableFlag && fs::exists(installDir / L"user_profiles_enabled", ec);

    if (userProfilesFlag) {
        fs::path appData = GetRoamingAppData();
        if (info.isV2) {
            info.profileDir = appData / L"foobar2000-v2";
        } else {
            info.profileDir = appData / L"foobar2000";
        }
    } else {
        fs::path profileSub = installDir / L"profile";
        if (fs::exists(profileSub, ec) || !fs::exists(installDir / L"configuration", ec)) {
            info.profileDir = profileSub;
        } else {
            info.profileDir = installDir;
        }
    }

    // Resolve playlists directory
    if (info.isV2) {
        info.playlistsDir = info.profileDir / L"playlists-v2.0";
    } else {
        fs::path v14 = info.profileDir / L"playlists-v1.4";
        if (fs::exists(v14, ec)) {
            info.playlistsDir = v14;
        } else {
            info.playlistsDir = v14; // foobar2000 1.4+ standard directory
        }
    }

    return info;
}

bool IsFoobar2000Running() {
    if (FindWindowW(kFoobarIpcWindowClass, nullptr) != nullptr) {
        return true;
    }

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return false;
    }

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool running = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"foobar2000.exe") == 0) {
                running = true;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return running;
}

bool WriteFoobar2000FplFile(const fs::path& fplPath,
                            const std::vector<fs::path>& trackPaths,
                            std::string* errorOut) {
    // Build UTF-8 string pool ("file://<WindowsNativePath>\0") and record byte offsets
    std::string stringPool;
    std::vector<uint32_t> uriOffsets;
    uriOffsets.reserve(trackPaths.size());

    for (const auto& p : trackPaths) {
        std::error_code ec;
        fs::path absPath = fs::weakly_canonical(p, ec);
        if (ec) absPath = p.lexically_normal();
        absPath.make_preferred();

        std::string utf8Path = PathToUtf8(absPath);
        std::replace(utf8Path.begin(), utf8Path.end(), '/', '\\');

        uriOffsets.push_back(static_cast<uint32_t>(stringPool.size()));
        stringPool += "file://";
        stringPool += utf8Path;
        stringPool.push_back('\0');
    }

    fs::path tmpPath = fplPath;
    tmpPath += L".musync.tmp";

    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (errorOut) *errorOut = "Could not create .fpl file: " + PathToUtf8(fplPath);
            return false;
        }

        // Classic FPL header (verified from sub_4569B0 when no cached inline metadata/stats)
        out.write(reinterpret_cast<const char*>(kFplClassicMagic.data()), kFplClassicMagic.size());
        WriteU32(out, static_cast<uint32_t>(stringPool.size()));
        if (!stringPool.empty()) {
            out.write(stringPool.data(), static_cast<std::streamsize>(stringPool.size()));
        }

        WriteU32(out, static_cast<uint32_t>(uriOffsets.size()));
        for (uint32_t offset : uriOffsets) {
            WriteU32(out, 0u);     // flags = 0 (no cached metadata/stats; foobar2000 resolves from metadb/file)
            WriteU32(out, offset); // byte offset of file:// URI in string pool
            WriteU32(out, 0u);     // subsong index = 0
        }

        out.flush();
        if (!out) {
            if (errorOut) *errorOut = "Error writing .fpl file: " + PathToUtf8(fplPath);
            return false;
        }
    }

    if (!MoveFileExW(tmpPath.c_str(), fplPath.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DWORD err = GetLastError();
        std::error_code ec;
        fs::remove(tmpPath, ec);
        if (errorOut) {
            *errorOut = "Failed to finalize .fpl file (Win32 error " + std::to_string(err) + ").";
        }
        return false;
    }

    return true;
}

bool ImportM3u8IntoFoobar2000Directory(const fs::path& m3u8Path,
                                       const std::string& playlistName,
                                       const fs::path& playlistsDir,
                                       bool* updatedExistingOut,
                                       size_t* trackCountOut,
                                       std::string* errorOut) {
    PlaylistData pl;
    if (!LoadM3u8Playlist(m3u8Path, nullptr, pl, errorOut)) {
        return false;
    }

    std::vector<fs::path> trackPaths;
    trackPaths.reserve(pl.tracks.size());
    for (const auto& t : pl.tracks) {
        trackPaths.push_back(t.filePath);
    }

    std::error_code ec;
    if (!fs::exists(playlistsDir, ec)) {
        fs::create_directories(playlistsDir, ec);
        if (ec) {
            if (errorOut) *errorOut = "Could not create foobar2000 playlists directory: " + ec.message();
            return false;
        }
    }

    fs::path indexPath = playlistsDir / L"index.dat";
    IndexDatFile idx;
    if (fs::exists(indexPath, ec) && fs::file_size(indexPath, ec) > 0) {
        if (!ReadIndexDat(indexPath, idx, errorOut)) {
            return false;
        }
    }

    // Write new .fpl chunk(s) (matching foobar2000's 8000-track chunking in sub_4C9128)
    std::vector<ChunkId> newChunks;
    std::vector<fs::path> writtenChunkFiles;

    if (!trackPaths.empty()) {
        const size_t chunkCount = std::max<size_t>(1, trackPaths.size() / kMaxTracksPerChunk);
        newChunks.reserve(chunkCount);

        for (size_t ci = 0; ci < chunkCount; ++ci) {
            const size_t beginIdx = (trackPaths.size() * ci) / chunkCount;
            const size_t endIdx = (trackPaths.size() * (ci + 1)) / chunkCount;

            ChunkId cid{};
            if (!GenerateRandomChunkId(cid)) {
                if (errorOut) *errorOut = "Failed to generate chunk GUID for foobar2000 playlist.";
                for (const auto& f : writtenChunkFiles) fs::remove(f, ec);
                return false;
            }

            std::vector<fs::path> slice(trackPaths.begin() + static_cast<std::ptrdiff_t>(beginIdx),
                                        trackPaths.begin() + static_cast<std::ptrdiff_t>(endIdx));
            fs::path chunkFile = playlistsDir / Utf8ToPath(ChunkIdToHex(cid) + ".fpl");
            if (!WriteFoobar2000FplFile(chunkFile, slice, errorOut)) {
                for (const auto& f : writtenChunkFiles) fs::remove(f, ec);
                return false;
            }
            newChunks.push_back(cid);
            writtenChunkFiles.push_back(std::move(chunkFile));
        }
    }

    // Find existing playlist with the same name (case-insensitive, matching sub_588086)
    const std::string targetName = playlistName.empty() ? PathToUtf8(m3u8Path.stem()) : playlistName;
    size_t existingIdx = idx.entries.size();
    for (size_t i = 0; i < idx.entries.size(); ++i) {
        if (Utf8EqualsIgnoreCase(idx.entries[i].name, targetName)) {
            existingIdx = i;
            break;
        }
    }

    std::vector<ChunkId> oldChunks;
    bool updatedExisting = (existingIdx < idx.entries.size());

    if (updatedExisting) {
        oldChunks = std::move(idx.entries[existingIdx].chunks);
        idx.entries[existingIdx].chunks = std::move(newChunks);
        idx.entries[existingIdx].focusedIndex = trackPaths.empty() ? 0xFFFFFFFFu : 0u;
    } else {
        IndexEntry entry;
        entry.name = targetName;
        entry.focusedIndex = trackPaths.empty() ? 0xFFFFFFFFu : 0u;
        entry.properties = {0, 0, 0, 0}; // uint32 numProps = 0 (matches foobar2000's serialized empty properties)
        entry.chunks = std::move(newChunks);
        idx.entries.push_back(std::move(entry));
        if (idx.activePlaylist == 0xFFFFFFFFu) {
            idx.activePlaylist = static_cast<uint32_t>(idx.entries.size() - 1);
        }
    }

    if (!WriteIndexDatAtomic(indexPath, idx, errorOut)) {
        for (const auto& f : writtenChunkFiles) fs::remove(f, ec);
        return false;
    }

    // Remove replaced old .fpl files only if no remaining playlist entry still references them
    if (!oldChunks.empty()) {
        std::unordered_set<std::string> referenced;
        for (const auto& e : idx.entries) {
            for (const auto& c : e.chunks) {
                referenced.insert(ChunkIdToHex(c));
            }
        }
        for (const auto& oldCid : oldChunks) {
            std::string hex = ChunkIdToHex(oldCid);
            if (!referenced.count(hex)) {
                fs::remove(playlistsDir / Utf8ToPath(hex + ".fpl"), ec);
            }
        }
    }

    if (updatedExistingOut) *updatedExistingOut = updatedExisting;
    if (trackCountOut) *trackCountOut = trackPaths.size();
    return true;
}

Foobar2000ImportResult ImportM3u8ToFoobar2000(const fs::path& m3u8Path,
                                              const std::string& playlistName) {
    Foobar2000ImportResult result;
    result.playlistName = playlistName.empty() ? PathToUtf8(m3u8Path.stem()) : playlistName;

    auto install = FindFoobar2000Installation();
    if (!install) {
        result.success = false;
        result.message = "foobar2000 does not appear to be installed on this computer.";
        return result;
    }

    if (IsFoobar2000Running()) {
        result.success = false;
        result.message = "Cannot import while foobar2000 is running. Please close foobar2000 and try again.";
        return result;
    }

    // Directly update foobar2000's playlists-v1.4 / playlists-v2.0 library on disk
    std::string err;
    bool updated = false;
    size_t count = 0;
    if (!ImportM3u8IntoFoobar2000Directory(m3u8Path, result.playlistName, install->playlistsDir,
                                           &updated, &count, &err)) {
        result.success = false;
        result.message = err;
        return result;
    }

    result.success = true;
    result.updatedExisting = updated;
    result.trackCount = count;
    result.message = (updated ? "Updated existing" : "Imported new") +
                     std::string(" playlist \"") + result.playlistName +
                     "\" (" + std::to_string(count) + " tracks) in foobar2000.";
    return result;
}

} // namespace musync

#endif // _WIN32
