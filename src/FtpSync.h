#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace musync {

struct FtpDeviceConfig {
    std::string name;
    std::string host;
    uint16_t port = 2121;
    std::string remotePath = "/Music";
    std::string username;          // Empty => "anonymous"
    std::string password;          // Empty => "anonymous@" when username is empty
    bool deleteExtraneous = false; // Delete remote audio/playlist files not in host library
    bool enabled = true;

    std::string DisplayName() const;
};

struct FtpRemoteEntry {
    std::string name;
    bool isDirectory = false;
    int64_t size = -1; // -1 if unknown
};

struct FtpSyncProgress {
    std::string deviceName;
    std::string stage;       // e.g. "Connecting", "Scanning remote", "Uploading", "Deleting", "Done"
    std::string currentItem; // Relative path of current file
    size_t completedItems = 0;
    size_t totalItems = 0;
};

struct FtpSyncResult {
    std::string deviceName;
    bool success = false;
    bool cancelled = false;
    size_t tracksUploaded = 0;
    size_t tracksSkipped = 0;
    size_t playlistsUploaded = 0;
    size_t filesDeleted = 0;
    uint64_t bytesUploaded = 0;
    std::string message;
};

// Lightweight, cross-platform RFC 959 / RFC 2428 / RFC 3659 FTP client over TCP sockets.
class FtpClient {
public:
    FtpClient();
    ~FtpClient();

    FtpClient(const FtpClient&) = delete;
    FtpClient& operator=(const FtpClient&) = delete;

    bool Connect(const std::string& host,
                 uint16_t port,
                 const std::string& username,
                 const std::string& password,
                 std::string* errorOut = nullptr,
                 const std::atomic<bool>* cancelFlag = nullptr);

    void Disconnect();
    bool IsConnected() const;

    bool ChangeDirectory(const std::string& remoteDir, std::string* errorOut = nullptr);
    bool MakeDirectory(const std::string& remoteDir, std::string* errorOut = nullptr);
    bool EnsureDirectoryRecursive(const std::string& remoteDir, std::string* errorOut = nullptr);
    bool ListDirectory(const std::string& remoteDir,
                       std::vector<FtpRemoteEntry>& outEntries,
                       std::string* errorOut = nullptr,
                       const std::atomic<bool>* cancelFlag = nullptr);
    bool UploadFile(const std::filesystem::path& localPath,
                    const std::string& remotePath,
                    uint64_t* bytesSentOut = nullptr,
                    std::string* errorOut = nullptr,
                    const std::atomic<bool>* cancelFlag = nullptr);
    bool DeleteRemoteFile(const std::string& remotePath, std::string* errorOut = nullptr);
    bool RemoveRemoteDirectory(const std::string& remoteDir, std::string* errorOut = nullptr);

private:
    struct Impl;
    Impl* m_impl = nullptr;
};

// Normalizes a remote POSIX-style path (leading '/', no trailing '/' except root "/").
std::string NormalizeRemotePath(const std::string& path);

// Tests connectivity and login to a configured FTP device (and checks/creates remotePath accessibility).
bool TestFtpDeviceConnection(const FtpDeviceConfig& device,
                             std::string* messageOut = nullptr,
                             const std::atomic<bool>* cancelFlag = nullptr);

// Syncs all audio tracks and .m3u8 playlists from localLibraryRoot to a single FTP device.
FtpSyncResult SyncLibraryToFtpDevice(
    const std::filesystem::path& localLibraryRoot,
    const FtpDeviceConfig& device,
    const std::function<void(const FtpSyncProgress&)>& progressCallback = nullptr,
    const std::atomic<bool>* cancelFlag = nullptr);

} // namespace musync
