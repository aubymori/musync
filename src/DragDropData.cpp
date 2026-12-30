#include "DragDropData.h"
#include "PlatformPaths.h"

#include <wx/clipbrd.h>
#include <wx/filename.h>

#include <sstream>

namespace musync {

namespace fs = std::filesystem;

wxDataFormat GetPlaylistDataFormat() {
    static const wxDataFormat fmt(wxS("application/x-musync-playlist"));
    return fmt;
}

wxDataFormat GetTracksDataFormat() {
    static const wxDataFormat fmt(wxS("application/x-musync-tracks"));
    return fmt;
}

PlaylistDataObject::PlaylistDataObject()
    : wxCustomDataObject(GetPlaylistDataFormat()) {}

PlaylistDataObject::PlaylistDataObject(const fs::path& playlistPath)
    : wxCustomDataObject(GetPlaylistDataFormat()) {
    SetPlaylistPath(playlistPath);
}

void PlaylistDataObject::SetPlaylistPath(const fs::path& playlistPath) {
    std::string utf8 = PathToUtf8(playlistPath);
    SetData(utf8.size(), utf8.data());
}

fs::path PlaylistDataObject::GetPlaylistPath() const {
    const size_t sz = GetSize();
    const void* ptr = GetData();
    if (!ptr || sz == 0) {
        return {};
    }
    std::string utf8(static_cast<const char*>(ptr), sz);
    return Utf8ToPath(utf8);
}

TracksDataObject::TracksDataObject()
    : wxCustomDataObject(GetTracksDataFormat()) {}

TracksDataObject::TracksDataObject(const TrackTransferPayload& payload)
    : wxCustomDataObject(GetTracksDataFormat()) {
    SetPayload(payload);
}

void TracksDataObject::SetPayload(const TrackTransferPayload& payload) {
    std::ostringstream oss;
    oss << payload.sourceId << '\n';
    for (size_t i = 0; i < payload.sourceIndices.size(); ++i) {
        if (i > 0) oss << ',';
        oss << payload.sourceIndices[i];
    }
    oss << '\n';
    for (const auto& p : payload.trackPaths) {
        std::string utf8 = PathToUtf8(p);
        for (char& c : utf8) {
            if (c == '\r' || c == '\n') c = ' ';
        }
        oss << utf8 << '\n';
    }
    std::string data = oss.str();
    SetData(data.size(), data.data());
}

TrackTransferPayload TracksDataObject::GetPayload() const {
    TrackTransferPayload payload;
    const size_t sz = GetSize();
    const void* ptr = GetData();
    if (!ptr || sz == 0) {
        return payload;
    }

    std::string raw(static_cast<const char*>(ptr), sz);
    std::istringstream iss(raw);
    std::string line;

    if (std::getline(iss, line)) {
        payload.sourceId = line;
    }
    if (std::getline(iss, line)) {
        std::istringstream idxStream(line);
        std::string token;
        while (std::getline(idxStream, token, ',')) {
            if (!token.empty()) {
                try {
                    payload.sourceIndices.push_back(static_cast<size_t>(std::stoull(token)));
                } catch (...) {
                }
            }
        }
    }
    while (std::getline(iss, line)) {
        if (!line.empty()) {
            payload.trackPaths.push_back(Utf8ToPath(line));
        }
    }
    return payload;
}

bool CopyTracksToClipboard(const std::vector<TrackInfo>& tracks) {
    if (tracks.empty()) {
        return false;
    }
    if (!wxTheClipboard->Open()) {
        return false;
    }

    TrackTransferPayload payload;
    payload.sourceId = "clipboard";
    payload.trackPaths.reserve(tracks.size());

    std::ostringstream textSummary;
    for (size_t i = 0; i < tracks.size(); ++i) {
        payload.trackPaths.push_back(tracks[i].filePath);
        if (i > 0) textSummary << "\n";
        textSummary << tracks[i].EffectiveArtist() << " - " << tracks[i].EffectiveTitle();
    }

    auto* composite = new wxDataObjectComposite();
    composite->Add(new TracksDataObject(payload), true);
    composite->Add(new wxTextDataObject(wxString::FromUTF8(textSummary.str())));

    bool ok = wxTheClipboard->SetData(composite);
    wxTheClipboard->Close();
    return ok;
}

bool ReadTracksFromClipboard(std::vector<fs::path>& outPaths) {
    outPaths.clear();
    if (!wxTheClipboard->Open()) {
        return false;
    }

    bool found = false;
    if (wxTheClipboard->IsSupported(GetTracksDataFormat())) {
        TracksDataObject obj;
        if (wxTheClipboard->GetData(obj)) {
            auto payload = obj.GetPayload();
            outPaths = std::move(payload.trackPaths);
            found = !outPaths.empty();
        }
    } else if (wxTheClipboard->IsSupported(wxDF_FILENAME)) {
        wxFileDataObject fileObj;
        if (wxTheClipboard->GetData(fileObj)) {
            const wxArrayString& files = fileObj.GetFilenames();
            for (const auto& f : files) {
                fs::path p = Utf8ToPath(std::string(f.ToUTF8()));
                if (IsAudioFile(p)) {
                    outPaths.push_back(std::move(p));
                }
            }
            found = !outPaths.empty();
        }
    }

    wxTheClipboard->Close();
    return found;
}

bool ClipboardHasTracks() {
    if (!wxTheClipboard->Open()) {
        return false;
    }
    bool supported = wxTheClipboard->IsSupported(GetTracksDataFormat()) ||
                     wxTheClipboard->IsSupported(wxDF_FILENAME);
    wxTheClipboard->Close();
    return supported;
}

} // namespace musync
