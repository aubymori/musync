#pragma once

#include "TrackMetadata.h"

#include <wx/dataobj.h>

#include <filesystem>
#include <string>
#include <vector>

namespace musync {

struct TrackTransferPayload {
    std::string sourceId;               // e.g. "library", "pane0", "pane1", "clipboard"
    std::vector<size_t> sourceIndices;  // Indices in source playlist (for same-pane reorder)
    std::vector<std::filesystem::path> trackPaths;
};

wxDataFormat GetPlaylistDataFormat();
wxDataFormat GetTracksDataFormat();

// Custom data object carrying a single .m3u8 playlist path.
class PlaylistDataObject : public wxCustomDataObject {
public:
    PlaylistDataObject();
    explicit PlaylistDataObject(const std::filesystem::path& playlistPath);

    void SetPlaylistPath(const std::filesystem::path& playlistPath);
    std::filesystem::path GetPlaylistPath() const;
};

// Custom data object carrying one or more track paths + drag source metadata.
class TracksDataObject : public wxCustomDataObject {
public:
    TracksDataObject();
    explicit TracksDataObject(const TrackTransferPayload& payload);

    void SetPayload(const TrackTransferPayload& payload);
    TrackTransferPayload GetPayload() const;
};

// Clipboard helpers for Copy/Cut/Paste of tracks (supports internal format + external file copy).
bool CopyTracksToClipboard(const std::vector<TrackInfo>& tracks);
bool ReadTracksFromClipboard(std::vector<std::filesystem::path>& outPaths);
bool ClipboardHasTracks();

} // namespace musync
