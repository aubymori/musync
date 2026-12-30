#include "FtpSync.h"
#include "PlatformPaths.h"
#include "TrackMetadata.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace musync {

namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;

void CloseSocket(SocketHandle& s) {
    if (s != kInvalidSocket) {
        closesocket(s);
        s = kInvalidSocket;
    }
}

void EnsureSocketsInitialized() {
    static std::once_flag once;
    std::call_once(once, []() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    });
}

int LastSocketError() {
    return WSAGetLastError();
}

bool SetNonBlocking(SocketHandle s, bool nonBlocking) {
    u_long mode = nonBlocking ? 1u : 0u;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
}

void SetSocketTimeouts(SocketHandle s, int timeoutMs) {
    DWORD tv = static_cast<DWORD>(timeoutMs);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
}
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;

void CloseSocket(SocketHandle& s) {
    if (s != kInvalidSocket) {
        ::close(s);
        s = kInvalidSocket;
    }
}

void EnsureSocketsInitialized() {}

int LastSocketError() {
    return errno;
}

bool SetNonBlocking(SocketHandle s, bool nonBlocking) {
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) return false;
    if (nonBlocking) flags |= O_NONBLOCK;
    else flags &= ~O_NONBLOCK;
    return fcntl(s, F_SETFL, flags) == 0;
}

void SetSocketTimeouts(SocketHandle s, int timeoutMs) {
    struct timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}
#endif

constexpr int kConnectTimeoutMs = 6000;
constexpr int kIoTimeoutMs = 15000;

bool IsCancelled(const std::atomic<bool>* cancelFlag) {
    return cancelFlag && cancelFlag->load(std::memory_order_relaxed);
}

SocketHandle ConnectTcp(const std::string& host,
                        uint16_t port,
                        std::string* peerIpOut,
                        std::string* errorOut,
                        const std::atomic<bool>* cancelFlag) {
    EnsureSocketsInitialized();

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    std::string portStr = std::to_string(port);
    addrinfo* res = nullptr;
    int rc = getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res);
    if (rc != 0 || !res) {
        if (errorOut) *errorOut = "Could not resolve host \"" + host + "\" (code " + std::to_string(rc) + ").";
        return kInvalidSocket;
    }

    SocketHandle connected = kInvalidSocket;
    int lastErr = 0;

    for (addrinfo* ai = res; ai != nullptr; ai = ai->ai_next) {
        if (IsCancelled(cancelFlag)) {
            freeaddrinfo(res);
            if (errorOut) *errorOut = "Cancelled.";
            return kInvalidSocket;
        }

        SocketHandle s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == kInvalidSocket) {
            lastErr = LastSocketError();
            continue;
        }

        SetNonBlocking(s, true);
        int c = ::connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
        bool ok = false;
        if (c == 0) {
            ok = true;
        } else {
            int err = LastSocketError();
#ifdef _WIN32
            bool inProgress = (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS);
#else
            bool inProgress = (err == EINPROGRESS || err == EWOULDBLOCK);
#endif
            if (inProgress) {
                int elapsed = 0;
                while (elapsed < kConnectTimeoutMs) {
                    if (IsCancelled(cancelFlag)) {
                        CloseSocket(s);
                        freeaddrinfo(res);
                        if (errorOut) *errorOut = "Cancelled.";
                        return kInvalidSocket;
                    }
                    fd_set wfds;
                    FD_ZERO(&wfds);
                    FD_SET(s, &wfds);
                    struct timeval tv{};
                    tv.tv_sec = 0;
                    tv.tv_usec = 200000; // 200ms slices for responsive cancellation
                    int sel = select(static_cast<int>(s) + 1, nullptr, &wfds, nullptr, &tv);
                    if (sel > 0) {
                        int soErr = 0;
                        socklen_t len = sizeof(soErr);
                        if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &len) == 0 &&
                            soErr == 0) {
                            ok = true;
                        } else {
                            lastErr = soErr;
                        }
                        break;
                    } else if (sel < 0) {
                        lastErr = LastSocketError();
                        break;
                    }
                    elapsed += 200;
                }
            } else {
                lastErr = err;
            }
        }

        if (ok) {
            SetNonBlocking(s, false);
            SetSocketTimeouts(s, kIoTimeoutMs);
            if (peerIpOut) {
                char ipBuf[INET6_ADDRSTRLEN] = {};
                if (ai->ai_family == AF_INET) {
                    auto* sin = reinterpret_cast<sockaddr_in*>(ai->ai_addr);
                    inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf));
                } else if (ai->ai_family == AF_INET6) {
                    auto* sin6 = reinterpret_cast<sockaddr_in6*>(ai->ai_addr);
                    inet_ntop(AF_INET6, &sin6->sin6_addr, ipBuf, sizeof(ipBuf));
                }
                *peerIpOut = ipBuf;
            }
            connected = s;
            break;
        }
        CloseSocket(s);
    }

    freeaddrinfo(res);
    if (connected == kInvalidSocket && errorOut) {
        *errorOut = "Could not connect to " + host + ":" + std::to_string(port) +
                    (lastErr != 0 ? (" (socket error " + std::to_string(lastErr) + ")") : " (timed out)");
    }
    return connected;
}

bool SendAll(SocketHandle s, const char* data, size_t len, std::string* errorOut,
             const std::atomic<bool>* cancelFlag = nullptr) {
    size_t sent = 0;
    while (sent < len) {
        if (IsCancelled(cancelFlag)) {
            if (errorOut) *errorOut = "Cancelled.";
            return false;
        }
        int chunk = static_cast<int>(std::min<size_t>(len - sent, 65536));
        int n = ::send(s, data + sent, chunk, 0);
        if (n <= 0) {
            if (errorOut) *errorOut = "Socket send failed (error " + std::to_string(LastSocketError()) + ").";
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

std::string JoinRemotePath(const std::string& base, const std::string& rel) {
    std::string b = NormalizeRemotePath(base);
    std::string r = rel;
    std::replace(r.begin(), r.end(), '\\', '/');
    while (!r.empty() && r.front() == '/') r.erase(r.begin());
    while (!r.empty() && r.back() == '/') r.pop_back();
    if (r.empty()) return b;
    if (b == "/") return "/" + r;
    return b + "/" + r;
}

std::string ParentRemotePath(const std::string& remoteFilePath) {
    std::string p = NormalizeRemotePath(remoteFilePath);
    auto slash = p.rfind('/');
    if (slash == std::string::npos || slash == 0) {
        return "/";
    }
    return p.substr(0, slash);
}

bool IsM3u8Path(const fs::path& p) {
    return ToLowerAscii(PathToUtf8(p.extension())) == ".m3u8";
}

bool IsSyncableExtension(const std::string& filename) {
    fs::path p = Utf8ToPath(filename);
    return IsAudioFile(p) || IsM3u8Path(p);
}

// Parse a single RFC 3659 MLSD line: "type=file;size=1234;modify=...; filename"
bool ParseMlsdLine(const std::string& line, FtpRemoteEntry& out) {
    auto sp = line.find(' ');
    if (sp == std::string::npos || sp + 1 >= line.size()) return false;
    std::string facts = line.substr(0, sp);
    std::string name = line.substr(sp + 1);
    while (!name.empty() && (name.back() == '\r' || name.back() == '\n')) name.pop_back();
    if (name.empty() || name == "." || name == "..") return false;

    out = FtpRemoteEntry{};
    out.name = name;

    std::istringstream iss(facts);
    std::string token;
    while (std::getline(iss, token, ';')) {
        auto eq = token.find('=');
        if (eq == std::string::npos) continue;
        std::string key = ToLowerAscii(token.substr(0, eq));
        std::string val = ToLowerAscii(token.substr(eq + 1));
        if (key == "type") {
            if (val == "cdir" || val == "pdir") return false;
            out.isDirectory = (val == "dir");
        } else if (key == "size") {
            try {
                out.size = std::stoll(val);
            } catch (...) {
                out.size = -1;
            }
        }
    }
    return true;
}

// Parse a Unix `ls -l` or DOS FTP LIST line
bool ParseListLine(std::string line, FtpRemoteEntry& out) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.empty()) return false;
    if (line.rfind("total ", 0) == 0) return false;

    out = FtpRemoteEntry{};

    // Unix style: drwxr-xr-x 2 user group 4096 Dec 30 12:00 Filename With Spaces
    if (line.size() >= 10 && (line[0] == 'd' || line[0] == '-' || line[0] == 'l')) {
        out.isDirectory = (line[0] == 'd');

        // Extract whitespace-separated tokens up to field 8; remainder is filename
        size_t pos = 0;
        std::vector<std::string> fields;
        while (pos < line.size() && fields.size() < 8) {
            while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
            size_t start = pos;
            while (pos < line.size() && line[pos] != ' ' && line[pos] != '\t') ++pos;
            if (pos > start) {
                fields.push_back(line.substr(start, pos - start));
            }
        }
        if (fields.size() < 8 || pos >= line.size()) return false;
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
        if (pos >= line.size()) return false;

        std::string name = line.substr(pos);
        if (line[0] == 'l') {
            auto arrow = name.find(" -> ");
            if (arrow != std::string::npos) name = name.substr(0, arrow);
        }
        if (name.empty() || name == "." || name == "..") return false;
        out.name = name;
        if (!out.isDirectory) {
            try {
                out.size = std::stoll(fields[4]);
            } catch (...) {
                out.size = -1;
            }
        }
        return true;
    }

    // DOS style: 12-30-26  05:10PM       <DIR>          Album Name
    //            12-30-26  05:10PM               123456 Song.mp3
    if (line.size() >= 20 && std::isdigit(static_cast<unsigned char>(line[0]))) {
        size_t pos = 0;
        std::vector<std::string> fields;
        while (pos < line.size() && fields.size() < 3) {
            while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
            size_t start = pos;
            while (pos < line.size() && line[pos] != ' ' && line[pos] != '\t') ++pos;
            if (pos > start) fields.push_back(line.substr(start, pos - start));
        }
        if (fields.size() < 3 || pos >= line.size()) return false;
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
        if (pos >= line.size()) return false;

        std::string name = line.substr(pos);
        if (name.empty() || name == "." || name == "..") return false;
        out.name = name;
        if (fields[2] == "<DIR>") {
            out.isDirectory = true;
        } else {
            out.isDirectory = false;
            try {
                out.size = std::stoll(fields[2]);
            } catch (...) {
                out.size = -1;
            }
        }
        return true;
    }

    return false;
}

} // namespace

std::string FtpDeviceConfig::DisplayName() const {
    if (!name.empty()) return name;
    if (!host.empty()) return host + ":" + std::to_string(port);
    return "Unnamed Device";
}

std::string NormalizeRemotePath(const std::string& path) {
    std::string p = path;
    std::replace(p.begin(), p.end(), '\\', '/');
    // Collapse duplicate slashes
    std::string out;
    out.reserve(p.size() + 1);
    for (char c : p) {
        if (c == '/' && !out.empty() && out.back() == '/') continue;
        out.push_back(c);
    }
    if (out.empty() || out.front() != '/') {
        out.insert(out.begin(), '/');
    }
    while (out.size() > 1 && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

// ---------------- FtpClient::Impl ----------------

struct FtpClient::Impl {
    SocketHandle ctrl = kInvalidSocket;
    std::string peerIp;
    std::string recvBuf;
    bool supportsMlsd = true;
    std::unordered_set<std::string> knownDirs;

    bool ReadLine(std::string& outLine, std::string* errorOut) {
        while (true) {
            auto nl = recvBuf.find('\n');
            if (nl != std::string::npos) {
                outLine = recvBuf.substr(0, nl);
                if (!outLine.empty() && outLine.back() == '\r') outLine.pop_back();
                recvBuf.erase(0, nl + 1);
                return true;
            }
            char tmp[2048];
            int n = ::recv(ctrl, tmp, sizeof(tmp), 0);
            if (n <= 0) {
                if (errorOut) *errorOut = "Connection closed or timed out while reading FTP response.";
                return false;
            }
            recvBuf.append(tmp, static_cast<size_t>(n));
            if (recvBuf.size() > 1024 * 1024) {
                if (errorOut) *errorOut = "FTP control response exceeded safety limit.";
                return false;
            }
        }
    }

    bool ReadResponse(int& outCode, std::string& outText, std::string* errorOut) {
        outCode = 0;
        outText.clear();

        std::string line;
        if (!ReadLine(line, errorOut)) return false;

        if (line.size() < 3 ||
            !std::isdigit(static_cast<unsigned char>(line[0])) ||
            !std::isdigit(static_cast<unsigned char>(line[1])) ||
            !std::isdigit(static_cast<unsigned char>(line[2]))) {
            if (errorOut) *errorOut = "Malformed FTP response: " + line;
            return false;
        }

        std::string codePrefix = line.substr(0, 3);
        outCode = std::atoi(codePrefix.c_str());
        outText = line;

        if (line.size() >= 4 && line[3] == '-') {
            std::string endPrefix = codePrefix + " ";
            while (true) {
                if (!ReadLine(line, errorOut)) return false;
                outText += "\n" + line;
                if (line.rfind(endPrefix, 0) == 0) {
                    break;
                }
            }
        }
        return true;
    }

    bool SendCommand(const std::string& cmd, int& outCode, std::string& outText, std::string* errorOut) {
        if (ctrl == kInvalidSocket) {
            if (errorOut) *errorOut = "Not connected to FTP server.";
            return false;
        }
        std::string wire = cmd + "\r\n";
        if (!SendAll(ctrl, wire.data(), wire.size(), errorOut)) {
            return false;
        }
        return ReadResponse(outCode, outText, errorOut);
    }

    SocketHandle OpenPassiveDataConnection(std::string* errorOut, const std::atomic<bool>* cancelFlag) {
        int code = 0;
        std::string resp;

        // Try PASV first (most widely supported on mobile & embedded FTP servers)
        if (SendCommand("PASV", code, resp, errorOut) && code == 227) {
            auto lp = resp.find('(');
            auto rp = resp.find(')', lp == std::string::npos ? 0 : lp);
            if (lp != std::string::npos && rp != std::string::npos && rp > lp + 1) {
                std::string nums = resp.substr(lp + 1, rp - lp - 1);
                int h1 = 0, h2 = 0, h3 = 0, h4 = 0, p1 = 0, p2 = 0;
                if (std::sscanf(nums.c_str(), "%d,%d,%d,%d,%d,%d", &h1, &h2, &h3, &h4, &p1, &p2) == 6) {
                    uint16_t dataPort = static_cast<uint16_t>((p1 << 8) | p2);
                    std::string dataHost = std::to_string(h1) + "." + std::to_string(h2) + "." +
                                           std::to_string(h3) + "." + std::to_string(h4);
                    if (dataHost == "0.0.0.0" || (!peerIp.empty() && peerIp == "127.0.0.1")) {
                        dataHost = peerIp;
                    }
                    return ConnectTcp(dataHost, dataPort, nullptr, errorOut, cancelFlag);
                }
            }
        }

        // Fallback to EPSV (RFC 2428, supports IPv4 and IPv6)
        if (SendCommand("EPSV", code, resp, errorOut) && code == 229) {
            auto lp = resp.find('(');
            auto rp = resp.find(')', lp == std::string::npos ? 0 : lp);
            if (lp != std::string::npos && rp != std::string::npos && rp > lp + 4) {
                char delim = resp[lp + 1];
                std::string inner = resp.substr(lp + 1, rp - lp - 1);
                // Format: |||port|
                size_t p3 = inner.rfind(delim);
                size_t p2 = (p3 != std::string::npos && p3 > 0) ? inner.rfind(delim, p3 - 1) : std::string::npos;
                if (p2 != std::string::npos && p3 != std::string::npos && p3 > p2 + 1) {
                    int port = std::atoi(inner.substr(p2 + 1, p3 - p2 - 1).c_str());
                    if (port > 0 && port <= 65535) {
                        return ConnectTcp(peerIp, static_cast<uint16_t>(port), nullptr, errorOut, cancelFlag);
                    }
                }
            }
        }

        if (errorOut && errorOut->empty()) {
            *errorOut = "Could not establish FTP passive data connection (" + resp + ").";
        }
        return kInvalidSocket;
    }
};

FtpClient::FtpClient()
    : m_impl(new Impl()) {}

FtpClient::~FtpClient() {
    Disconnect();
    delete m_impl;
}

bool FtpClient::Connect(const std::string& host,
                        uint16_t port,
                        const std::string& username,
                        const std::string& password,
                        std::string* errorOut,
                        const std::atomic<bool>* cancelFlag) {
    Disconnect();

    if (host.empty() || port == 0) {
        if (errorOut) *errorOut = "Invalid FTP host or port.";
        return false;
    }

    m_impl->ctrl = ConnectTcp(host, port, &m_impl->peerIp, errorOut, cancelFlag);
    if (m_impl->ctrl == kInvalidSocket) {
        return false;
    }

    int code = 0;
    std::string resp;
    if (!m_impl->ReadResponse(code, resp, errorOut) || code != 220) {
        if (errorOut && errorOut->empty()) *errorOut = "Unexpected FTP greeting: " + resp;
        Disconnect();
        return false;
    }

    const std::string user = username.empty() ? "anonymous" : username;
    const std::string pass = (username.empty() && password.empty()) ? "anonymous@" : password;

    if (!m_impl->SendCommand("USER " + user, code, resp, errorOut)) {
        Disconnect();
        return false;
    }
    if (code == 331) {
        if (!m_impl->SendCommand("PASS " + pass, code, resp, errorOut)) {
            Disconnect();
            return false;
        }
    }
    if (code != 230 && code != 202) {
        if (errorOut) *errorOut = "FTP login failed: " + resp;
        Disconnect();
        return false;
    }

    // Best-effort UTF-8 mode and required binary transfer mode
    m_impl->SendCommand("OPTS UTF8 ON", code, resp, nullptr);
    if (!m_impl->SendCommand("TYPE I", code, resp, errorOut) || code != 200) {
        if (errorOut && errorOut->empty()) *errorOut = "Failed to set FTP binary mode: " + resp;
        Disconnect();
        return false;
    }

    m_impl->supportsMlsd = true;
    m_impl->knownDirs.clear();
    return true;
}

void FtpClient::Disconnect() {
    if (m_impl && m_impl->ctrl != kInvalidSocket) {
        int code = 0;
        std::string resp;
        m_impl->SendCommand("QUIT", code, resp, nullptr);
        CloseSocket(m_impl->ctrl);
        m_impl->recvBuf.clear();
        m_impl->knownDirs.clear();
    }
}

bool FtpClient::IsConnected() const {
    return m_impl && m_impl->ctrl != kInvalidSocket;
}

bool FtpClient::ChangeDirectory(const std::string& remoteDir, std::string* errorOut) {
    int code = 0;
    std::string resp;
    std::string norm = NormalizeRemotePath(remoteDir);
    if (!m_impl->SendCommand("CWD " + norm, code, resp, errorOut)) {
        return false;
    }
    if (code != 250) {
        if (errorOut) *errorOut = "CWD " + norm + " failed: " + resp;
        return false;
    }
    return true;
}

bool FtpClient::MakeDirectory(const std::string& remoteDir, std::string* errorOut) {
    int code = 0;
    std::string resp;
    std::string norm = NormalizeRemotePath(remoteDir);
    if (!m_impl->SendCommand("MKD " + norm, code, resp, errorOut)) {
        return false;
    }
    if (code == 257 || code == 250) {
        return true;
    }
    // 550 often means directory already exists; verify via CWD
    if (ChangeDirectory(norm, nullptr)) {
        return true;
    }
    if (errorOut) *errorOut = "MKD " + norm + " failed: " + resp;
    return false;
}

bool FtpClient::EnsureDirectoryRecursive(const std::string& remoteDir, std::string* errorOut) {
    std::string norm = NormalizeRemotePath(remoteDir);
    if (norm == "/" || m_impl->knownDirs.count(norm)) {
        return true;
    }

    // Fast path: check if full directory already exists
    if (ChangeDirectory(norm, nullptr)) {
        m_impl->knownDirs.insert(norm);
        return true;
    }

    // Create each segment top-down
    std::string current;
    size_t pos = 1;
    while (pos <= norm.size()) {
        size_t slash = norm.find('/', pos);
        std::string segment = (slash == std::string::npos) ? norm.substr(pos) : norm.substr(pos, slash - pos);
        if (!segment.empty()) {
            current += "/" + segment;
            if (!m_impl->knownDirs.count(current)) {
                if (!MakeDirectory(current, errorOut)) {
                    return false;
                }
                m_impl->knownDirs.insert(current);
            }
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return true;
}

bool FtpClient::ListDirectory(const std::string& remoteDir,
                              std::vector<FtpRemoteEntry>& outEntries,
                              std::string* errorOut,
                              const std::atomic<bool>* cancelFlag) {
    outEntries.clear();
    std::string norm = NormalizeRemotePath(remoteDir);

    auto runListing = [&](const std::string& cmd, bool useMlsd, std::string& rawOut, int& cmdCode) -> bool {
        rawOut.clear();
        cmdCode = 0;

        SocketHandle dataSock = m_impl->OpenPassiveDataConnection(errorOut, cancelFlag);
        if (dataSock == kInvalidSocket) return false;

        std::string resp;
        if (!m_impl->SendCommand(cmd, cmdCode, resp, errorOut)) {
            CloseSocket(dataSock);
            return false;
        }
        if (cmdCode != 150 && cmdCode != 125) {
            CloseSocket(dataSock);
            return false;
        }

        char buf[8192];
        while (true) {
            if (IsCancelled(cancelFlag)) {
                CloseSocket(dataSock);
                if (errorOut) *errorOut = "Cancelled.";
                return false;
            }
            int n = ::recv(dataSock, buf, sizeof(buf), 0);
            if (n > 0) {
                rawOut.append(buf, static_cast<size_t>(n));
            } else {
                break;
            }
        }
        CloseSocket(dataSock);

        int endCode = 0;
        std::string endResp;
        if (!m_impl->ReadResponse(endCode, endResp, errorOut) || (endCode != 226 && endCode != 250)) {
            if (errorOut && errorOut->empty()) *errorOut = "FTP listing did not complete cleanly: " + endResp;
            return false;
        }

        std::istringstream iss(rawOut);
        std::string line;
        while (std::getline(iss, line)) {
            FtpRemoteEntry entry;
            bool parsed = useMlsd ? ParseMlsdLine(line, entry) : ParseListLine(line, entry);
            if (parsed) {
                outEntries.push_back(std::move(entry));
            }
        }
        return true;
    };

    if (m_impl->supportsMlsd) {
        std::string raw;
        int code = 0;
        if (runListing("MLSD " + norm, true, raw, code)) {
            return true;
        }
        if (IsCancelled(cancelFlag)) return false;
        if (code == 500 || code == 502 || code == 504) {
            m_impl->supportsMlsd = false;
        } else if (code == 550) {
            // Directory doesn't exist
            return false;
        }
    }

    // Fallback: CWD + LIST
    if (!ChangeDirectory(norm, errorOut)) {
        return false;
    }
    std::string raw;
    int code = 0;
    return runListing("LIST", false, raw, code);
}

bool FtpClient::UploadFile(const fs::path& localPath,
                           const std::string& remotePath,
                           uint64_t* bytesSentOut,
                           std::string* errorOut,
                           const std::atomic<bool>* cancelFlag) {
    if (bytesSentOut) *bytesSentOut = 0;

    std::ifstream in(localPath, std::ios::binary);
    if (!in) {
        if (errorOut) *errorOut = "Could not read local file: " + PathToUtf8(localPath);
        return false;
    }

    std::string norm = NormalizeRemotePath(remotePath);
    SocketHandle dataSock = m_impl->OpenPassiveDataConnection(errorOut, cancelFlag);
    if (dataSock == kInvalidSocket) {
        return false;
    }

    int code = 0;
    std::string resp;
    if (!m_impl->SendCommand("STOR " + norm, code, resp, errorOut) || (code != 150 && code != 125)) {
        CloseSocket(dataSock);
        if (errorOut && errorOut->empty()) *errorOut = "STOR " + norm + " rejected: " + resp;
        return false;
    }

    std::vector<char> buf(65536);
    uint64_t totalSent = 0;
    bool sendOk = true;

    while (in) {
        if (IsCancelled(cancelFlag)) {
            sendOk = false;
            if (errorOut) *errorOut = "Cancelled.";
            break;
        }
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        std::streamsize got = in.gcount();
        if (got > 0) {
            if (!SendAll(dataSock, buf.data(), static_cast<size_t>(got), errorOut, cancelFlag)) {
                sendOk = false;
                break;
            }
            totalSent += static_cast<uint64_t>(got);
        }
    }

#ifdef _WIN32
    shutdown(dataSock, SD_SEND);
#else
    shutdown(dataSock, SHUT_WR);
#endif
    CloseSocket(dataSock);

    int endCode = 0;
    std::string endResp;
    bool gotFinal = m_impl->ReadResponse(endCode, endResp, sendOk ? errorOut : nullptr);
    if (!sendOk) {
        return false;
    }
    if (!gotFinal || (endCode != 226 && endCode != 250)) {
        if (errorOut && errorOut->empty()) *errorOut = "Upload completion failed for " + norm + ": " + endResp;
        return false;
    }

    if (bytesSentOut) *bytesSentOut = totalSent;
    return true;
}

bool FtpClient::DeleteRemoteFile(const std::string& remotePath, std::string* errorOut) {
    int code = 0;
    std::string resp;
    std::string norm = NormalizeRemotePath(remotePath);
    if (!m_impl->SendCommand("DELE " + norm, code, resp, errorOut) || code != 250) {
        if (errorOut && errorOut->empty()) *errorOut = "DELE " + norm + " failed: " + resp;
        return false;
    }
    return true;
}

bool FtpClient::RemoveRemoteDirectory(const std::string& remoteDir, std::string* errorOut) {
    int code = 0;
    std::string resp;
    std::string norm = NormalizeRemotePath(remoteDir);
    if (!m_impl->SendCommand("RMD " + norm, code, resp, errorOut) || code != 250) {
        if (errorOut && errorOut->empty()) *errorOut = "RMD " + norm + " failed: " + resp;
        return false;
    }
    m_impl->knownDirs.erase(norm);
    return true;
}

// ---------------- High-Level Sync Engine ----------------

bool TestFtpDeviceConnection(const FtpDeviceConfig& device,
                             std::string* messageOut,
                             const std::atomic<bool>* cancelFlag) {
    FtpClient client;
    std::string err;
    if (!client.Connect(device.host, device.port, device.username, device.password, &err, cancelFlag)) {
        if (messageOut) *messageOut = err;
        return false;
    }

    std::string remoteRoot = NormalizeRemotePath(device.remotePath);
    bool rootExists = client.ChangeDirectory(remoteRoot, nullptr);
    client.Disconnect();

    if (messageOut) {
        if (rootExists) {
            *messageOut = "Connected to " + device.host + ":" + std::to_string(device.port) +
                          " (remote folder \"" + remoteRoot + "\" exists).";
        } else {
            *messageOut = "Connected to " + device.host + ":" + std::to_string(device.port) +
                          " (remote folder \"" + remoteRoot + "\" will be created on sync).";
        }
    }
    return true;
}

namespace {

struct LocalSyncFile {
    fs::path localPath;
    std::string relPosix;
    uint64_t size = 0;
    bool isPlaylist = false;
};

void ScanRemoteRecursive(FtpClient& client,
                         const std::string& remoteRoot,
                         const std::string& relSubdir,
                         std::unordered_map<std::string, int64_t>& outRemoteFiles,
                         std::vector<std::string>& outRemoteDirs,
                         const std::atomic<bool>* cancelFlag) {
    if (IsCancelled(cancelFlag)) return;

    std::string fullDir = relSubdir.empty() ? remoteRoot : JoinRemotePath(remoteRoot, relSubdir);
    std::vector<FtpRemoteEntry> entries;
    if (!client.ListDirectory(fullDir, entries, nullptr, cancelFlag)) {
        return;
    }

    for (const auto& e : entries) {
        if (IsCancelled(cancelFlag)) return;
        std::string childRel = relSubdir.empty() ? e.name : (relSubdir + "/" + e.name);
        if (e.isDirectory) {
            outRemoteDirs.push_back(childRel);
            ScanRemoteRecursive(client, remoteRoot, childRel, outRemoteFiles, outRemoteDirs, cancelFlag);
        } else {
            outRemoteFiles[childRel] = e.size;
        }
    }
}

} // namespace

FtpSyncResult SyncLibraryToFtpDevice(
    const fs::path& localLibraryRoot,
    const FtpDeviceConfig& device,
    const std::function<void(const FtpSyncProgress&)>& progressCallback,
    const std::atomic<bool>* cancelFlag) {
    FtpSyncResult result;
    result.deviceName = device.DisplayName();

    auto report = [&](const std::string& stage, const std::string& item, size_t done, size_t total) {
        if (progressCallback) {
            progressCallback(FtpSyncProgress{result.deviceName, stage, item, done, total});
        }
    };

    std::error_code ec;
    if (localLibraryRoot.empty() || !fs::exists(localLibraryRoot, ec) || !fs::is_directory(localLibraryRoot, ec)) {
        result.message = "Local music library folder does not exist: " + PathToUtf8(localLibraryRoot);
        return result;
    }

    // 1. Collect all local audio tracks and .m3u8 playlists
    report("Scanning local library", "", 0, 0);
    std::vector<LocalSyncFile> localFiles;
    std::unordered_set<std::string> localRelSet;

    auto opts = fs::directory_options::skip_permission_denied;
    fs::recursive_directory_iterator it(localLibraryRoot, opts, ec);
    fs::recursive_directory_iterator end;
    while (!ec && it != end) {
        if (IsCancelled(cancelFlag)) {
            result.cancelled = true;
            result.message = "Sync cancelled.";
            return result;
        }
        std::error_code entryEc;
        if (it->is_regular_file(entryEc)) {
            const fs::path& p = it->path();
            bool isPl = IsM3u8Path(p);
            bool isAud = !isPl && IsAudioFile(p);
            if (isPl || isAud) {
                fs::path rel = fs::relative(p, localLibraryRoot, entryEc);
                if (!entryEc && !rel.empty()) {
                    std::string relStr = PathToUtf8(rel);
                    std::replace(relStr.begin(), relStr.end(), '\\', '/');
                    uint64_t sz = it->file_size(entryEc);
                    if (entryEc) sz = 0;

                    localRelSet.insert(relStr);
                    localFiles.push_back(LocalSyncFile{p, std::move(relStr), sz, isPl});
                }
            }
        }
        it.increment(ec);
        if (ec) ec.clear();
    }

    // Sort: audio tracks first, then playlists (deterministic ordering)
    std::sort(localFiles.begin(), localFiles.end(), [](const LocalSyncFile& a, const LocalSyncFile& b) {
        if (a.isPlaylist != b.isPlaylist) return !a.isPlaylist;
        return CaseInsensitiveLess(a.relPosix, b.relPosix);
    });

    // 2. Connect to FTP device
    report("Connecting", device.host + ":" + std::to_string(device.port), 0, localFiles.size());
    FtpClient client;
    std::string err;
    if (!client.Connect(device.host, device.port, device.username, device.password, &err, cancelFlag)) {
        result.cancelled = IsCancelled(cancelFlag);
        result.message = err;
        return result;
    }

    const std::string remoteRoot = NormalizeRemotePath(device.remotePath);
    if (!client.EnsureDirectoryRecursive(remoteRoot, &err)) {
        result.message = "Failed to prepare remote directory \"" + remoteRoot + "\": " + err;
        client.Disconnect();
        return result;
    }

    // 3. Scan existing remote files for incremental skip & optional deletion
    report("Scanning device", remoteRoot, 0, localFiles.size());
    std::unordered_map<std::string, int64_t> remoteFiles;
    std::vector<std::string> remoteDirs;
    ScanRemoteRecursive(client, remoteRoot, "", remoteFiles, remoteDirs, cancelFlag);
    if (IsCancelled(cancelFlag)) {
        client.Disconnect();
        result.cancelled = true;
        result.message = "Sync cancelled.";
        return result;
    }

    // 4. Upload missing/changed tracks and all playlists
    size_t completed = 0;
    const size_t total = localFiles.size();

    for (const auto& lf : localFiles) {
        if (IsCancelled(cancelFlag)) {
            client.Disconnect();
            result.cancelled = true;
            result.message = "Sync cancelled.";
            return result;
        }

        // Skip unchanged audio tracks (matching exact byte size); always upload .m3u8 playlists
        if (!lf.isPlaylist) {
            auto rit = remoteFiles.find(lf.relPosix);
            if (rit != remoteFiles.end() && rit->second >= 0 &&
                static_cast<uint64_t>(rit->second) == lf.size) {
                ++result.tracksSkipped;
                ++completed;
                report("Skipping unchanged", lf.relPosix, completed, total);
                continue;
            }
        }

        std::string remoteFile = JoinRemotePath(remoteRoot, lf.relPosix);
        std::string remoteParent = ParentRemotePath(remoteFile);
        if (!client.EnsureDirectoryRecursive(remoteParent, &err)) {
            client.Disconnect();
            result.message = "Failed to create remote directory \"" + remoteParent + "\": " + err;
            return result;
        }

        report(lf.isPlaylist ? "Uploading playlist" : "Uploading track", lf.relPosix, completed, total);
        uint64_t sent = 0;
        if (!client.UploadFile(lf.localPath, remoteFile, &sent, &err, cancelFlag)) {
            client.Disconnect();
            result.cancelled = IsCancelled(cancelFlag);
            result.message = "Failed to upload \"" + lf.relPosix + "\": " + err;
            return result;
        }

        result.bytesUploaded += sent;
        if (lf.isPlaylist) ++result.playlistsUploaded;
        else ++result.tracksUploaded;
        ++completed;
        report(lf.isPlaylist ? "Uploaded playlist" : "Uploaded track", lf.relPosix, completed, total);
    }

    // 5. Optional deletion of extraneous remote tracks/playlists
    if (device.deleteExtraneous) {
        for (const auto& [relPath, sz] : remoteFiles) {
            if (IsCancelled(cancelFlag)) {
                client.Disconnect();
                result.cancelled = true;
                result.message = "Sync cancelled.";
                return result;
            }
            (void)sz;
            if (!localRelSet.count(relPath) && IsSyncableExtension(relPath)) {
                std::string remoteFile = JoinRemotePath(remoteRoot, relPath);
                report("Deleting removed file", relPath, completed, total);
                if (client.DeleteRemoteFile(remoteFile, nullptr)) {
                    ++result.filesDeleted;
                }
            }
        }

        // Remove empty directories deepest-first
        std::sort(remoteDirs.begin(), remoteDirs.end(), [](const std::string& a, const std::string& b) {
            auto da = std::count(a.begin(), a.end(), '/');
            auto db = std::count(b.begin(), b.end(), '/');
            if (da != db) return da > db;
            return a.size() > b.size();
        });
        for (const auto& relDir : remoteDirs) {
            client.RemoveRemoteDirectory(JoinRemotePath(remoteRoot, relDir), nullptr);
        }
    }

    client.Disconnect();
    result.success = true;

    std::ostringstream summary;
    summary << "Synced to " << result.deviceName << ": "
            << result.tracksUploaded << " tracks uploaded, "
            << result.tracksSkipped << " skipped, "
            << result.playlistsUploaded << " playlists uploaded";
    if (result.filesDeleted > 0) {
        summary << ", " << result.filesDeleted << " deleted";
    }
    summary << ".";
    result.message = summary.str();
    report("Done", result.message, total, total);
    return result;
}

} // namespace musync
