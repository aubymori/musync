#include "PlatformPaths.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#else
#include <pwd.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace musync {

namespace fs = std::filesystem;

std::string PathToUtf8(const fs::path& p) {
#if defined(__cpp_char8_t)
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
#else
    return p.u8string();
#endif
}

fs::path Utf8ToPath(const std::string& utf8) {
#if defined(__cpp_char8_t)
    std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
    return fs::path(u8);
#else
    return fs::u8path(utf8);
#endif
}

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool CaseInsensitiveLess(const std::string& a, const std::string& b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
        unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
        if (ca != cb) {
            return ca < cb;
        }
    }
    if (a.size() != b.size()) {
        return a.size() < b.size();
    }
    return a < b;
}

std::string MakePathLookupKey(const fs::path& p) {
    std::error_code ec;
    fs::path normalized = fs::weakly_canonical(p, ec);
    if (ec) {
        normalized = p.lexically_normal();
    }
    std::string key = PathToUtf8(normalized);
#ifdef _WIN32
    std::replace(key.begin(), key.end(), '\\', '/');
    key = ToLowerAscii(std::move(key));
#endif
    return key;
}

#ifndef _WIN32
namespace {

fs::path GetUnixHomeDir() {
    if (const char* home = std::getenv("HOME"); home && *home) {
        return fs::path(home);
    }
    if (struct passwd* pw = getpwuid(getuid()); pw && pw->pw_dir && *pw->pw_dir) {
        return fs::path(pw->pw_dir);
    }
    return fs::current_path();
}

#if !defined(__APPLE__)
fs::path TryParseXdgMusicDir(const fs::path& home) {
    fs::path configHome;
    if (const char* xdgCfg = std::getenv("XDG_CONFIG_HOME"); xdgCfg && *xdgCfg) {
        configHome = fs::path(xdgCfg);
    } else {
        configHome = home / ".config";
    }

    std::ifstream in(configHome / "user-dirs.dirs");
    if (!in) {
        return {};
    }

    std::string line;
    const std::string prefix = "XDG_MUSIC_DIR=";
    while (std::getline(in, line)) {
        // Trim leading whitespace
        size_t pos = line.find_first_not_of(" \t");
        if (pos == std::string::npos || line[pos] == '#') {
            continue;
        }
        if (line.compare(pos, prefix.size(), prefix) == 0) {
            std::string val = line.substr(pos + prefix.size());
            // Strip quotes and trailing whitespace/CR
            while (!val.empty() && (val.back() == '\r' || val.back() == ' ' || val.back() == '\t')) {
                val.pop_back();
            }
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.substr(1, val.size() - 2);
            }
            const std::string homeVar = "$HOME";
            if (val.rfind(homeVar, 0) == 0) {
                std::string suffix = val.substr(homeVar.size());
                if (!suffix.empty() && suffix.front() == '/') {
                    suffix.erase(suffix.begin());
                }
                return home / Utf8ToPath(suffix);
            }
            if (!val.empty()) {
                return Utf8ToPath(val);
            }
        }
    }
    return {};
}
#endif

} // namespace
#endif

std::filesystem::path GetDefaultMusicFolder() {
#ifdef _WIN32
    PWSTR rawPath = nullptr;
    HRESULT hr = SHGetKnownFolderPath(FOLDERID_Music, KF_FLAG_DEFAULT, nullptr, &rawPath);
    if (SUCCEEDED(hr) && rawPath != nullptr) {
        fs::path result(rawPath);
        CoTaskMemFree(rawPath);
        return result;
    }
    if (rawPath != nullptr) {
        CoTaskMemFree(rawPath);
    }
    if (const char* userProfile = std::getenv("USERPROFILE"); userProfile && *userProfile) {
        return fs::path(userProfile) / "Music";
    }
    return fs::current_path();
#else
    fs::path home = GetUnixHomeDir();
#if !defined(__APPLE__)
    fs::path xdg = TryParseXdgMusicDir(home);
    if (!xdg.empty()) {
        return xdg;
    }
#endif
    return home / "Music";
#endif
}

} // namespace musync
