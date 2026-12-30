#include "PlaylistPane.h"
#include "DragDropData.h"
#include "LibraryBrowserPanel.h"
#include "PlatformPaths.h"

#include <wx/dcclient.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/statline.h>

#include <algorithm>
#include <unordered_set>

namespace musync {

namespace fs = std::filesystem;

namespace {

enum {
    ID_PANE_CUT = wxID_HIGHEST + 200,
    ID_PANE_COPY,
    ID_PANE_PASTE,
    ID_PANE_DELETE,
    ID_PANE_SELECT_ALL,
    ID_PANE_MOVE_UP,
    ID_PANE_MOVE_DOWN,
    ID_PANE_UNDO,
    ID_PANE_REDO
};

constexpr size_t kMaxUndoDepth = 100;

} // namespace

// ---------------- Drop Target for wxListCtrl ----------------

class PlaylistPane::ListDropTarget : public wxDropTarget {
public:
    explicit ListDropTarget(PlaylistPane* owner)
        : m_owner(owner) {
        auto* composite = new wxDataObjectComposite();
        m_playlistObj = new PlaylistDataObject();
        m_tracksObj = new TracksDataObject();
        m_fileObj = new wxFileDataObject();
        composite->Add(m_playlistObj, false);
        composite->Add(m_tracksObj, true);
        composite->Add(m_fileObj, false);
        SetDataObject(composite);
    }

    wxDragResult OnEnter(wxCoord x, wxCoord y, wxDragResult defResult) override {
        return OnDragOver(x, y, defResult);
    }

    wxDragResult OnDragOver(wxCoord x, wxCoord y, wxDragResult defResult) override {
        const auto& dragState = GetActiveDragState();

        if (dragState.kind == ActiveDragKind::Playlist) {
            m_owner->ClearDropIndicator();
            return wxDragCopy;
        }

        // Auto-scroll when hovering near top/bottom edge of list
        const wxSize sz = m_owner->m_listCtrl->GetClientSize();
        const int itemCount = m_owner->m_listCtrl->GetItemCount();
        if (itemCount > 0) {
            long topItem = m_owner->m_listCtrl->GetTopItem();
            if (y < 36 && topItem > 0) {
                m_owner->ClearDropIndicator();
                m_owner->m_listCtrl->EnsureVisible(topItem - 1);
            } else if (y > sz.y - 24) {
                long bottomIdx = std::min<long>(itemCount - 1, topItem + m_owner->m_listCtrl->GetCountPerPage());
                if (bottomIdx < itemCount) {
                    m_owner->ClearDropIndicator();
                    m_owner->m_listCtrl->EnsureVisible(bottomIdx);
                }
            }
        }

        size_t insertIdx = m_owner->ComputeDropIndex(wxPoint(x, y));
        m_owner->DrawDropIndicator(static_cast<long>(insertIdx));

        if (dragState.kind == ActiveDragKind::Tracks && dragState.sourceId == m_owner->m_paneId) {
            return wxDragMove;
        }
        return (defResult == wxDragMove) ? wxDragMove : wxDragCopy;
    }

    void OnLeave() override {
        m_owner->ClearDropIndicator();
    }

    wxDragResult OnData(wxCoord x, wxCoord y, wxDragResult defResult) override {
        m_owner->ClearDropIndicator();

        if (!GetData()) {
            return wxDragNone;
        }

        auto* composite = static_cast<wxDataObjectComposite*>(GetDataObject());
        wxDataFormat fmt = composite->GetReceivedFormat();

        if (fmt == GetPlaylistDataFormat()) {
            fs::path plPath = m_playlistObj->GetPlaylistPath();
            if (!plPath.empty()) {
                m_owner->LoadPlaylist(plPath);
                return wxDragCopy;
            }
            return wxDragNone;
        }

        const size_t insertIdx = m_owner->ComputeDropIndex(wxPoint(x, y));

        if (fmt == GetTracksDataFormat()) {
            TrackTransferPayload payload = m_tracksObj->GetPayload();
            if (payload.trackPaths.empty()) {
                return wxDragNone;
            }

            // Reorder within the same playlist pane
            if (payload.sourceId == m_owner->m_paneId && !payload.sourceIndices.empty()) {
                m_owner->MoveTracksWithinPane(payload.sourceIndices, insertIdx);
                return wxDragMove;
            }

            const MusicLibrary* lib = m_owner->m_callbacks.getLibrary ? m_owner->m_callbacks.getLibrary() : nullptr;
            std::vector<TrackInfo> tracks;
            tracks.reserve(payload.trackPaths.size());
            for (const auto& p : payload.trackPaths) {
                tracks.push_back(lib ? lib->ResolveTrack(p) : ReadTrackMetadata(p));
            }
            m_owner->InsertTracksAt(insertIdx, tracks);

            if (defResult == wxDragMove &&
                payload.sourceId != "library" &&
                payload.sourceId != "clipboard" &&
                payload.sourceId != m_owner->m_paneId &&
                !payload.sourceIndices.empty() &&
                m_owner->m_callbacks.onRemoveMovedFromPane) {
                m_owner->m_callbacks.onRemoveMovedFromPane(payload.sourceId, payload.sourceIndices);
                return wxDragMove;
            }
            return wxDragCopy;
        }

        if (fmt == wxDF_FILENAME) {
            const wxArrayString& files = m_fileObj->GetFilenames();
            const MusicLibrary* lib = m_owner->m_callbacks.getLibrary ? m_owner->m_callbacks.getLibrary() : nullptr;

            // If a single .m3u8 file is dropped from OS file manager, load it as a playlist
            if (files.GetCount() == 1) {
                fs::path p = Utf8ToPath(std::string(files[0].ToUTF8()));
                if (ToLowerAscii(PathToUtf8(p.extension())) == ".m3u8") {
                    m_owner->LoadPlaylist(p);
                    return wxDragCopy;
                }
            }

            std::vector<TrackInfo> tracks;
            for (const auto& f : files) {
                fs::path p = Utf8ToPath(std::string(f.ToUTF8()));
                if (IsAudioFile(p)) {
                    tracks.push_back(lib ? lib->ResolveTrack(p) : ReadTrackMetadata(p));
                }
            }
            if (!tracks.empty()) {
                m_owner->InsertTracksAt(insertIdx, tracks);
                return wxDragCopy;
            }
        }

        return wxDragNone;
    }

private:
    PlaylistPane* m_owner;
    PlaylistDataObject* m_playlistObj = nullptr;
    TracksDataObject* m_tracksObj = nullptr;
    wxFileDataObject* m_fileObj = nullptr;
};

// ---------------- Drop Target for Header/Container ----------------

class PlaylistPane::PaneDropTarget : public wxDropTarget {
public:
    explicit PaneDropTarget(PlaylistPane* owner)
        : m_owner(owner) {
        auto* composite = new wxDataObjectComposite();
        m_playlistObj = new PlaylistDataObject();
        m_tracksObj = new TracksDataObject();
        composite->Add(m_playlistObj, true);
        composite->Add(m_tracksObj, false);
        SetDataObject(composite);
    }

    wxDragResult OnData(wxCoord /*x*/, wxCoord /*y*/, wxDragResult defResult) override {
        if (!GetData()) return wxDragNone;
        auto* composite = static_cast<wxDataObjectComposite*>(GetDataObject());
        wxDataFormat fmt = composite->GetReceivedFormat();

        if (fmt == GetPlaylistDataFormat()) {
            fs::path plPath = m_playlistObj->GetPlaylistPath();
            if (!plPath.empty()) {
                m_owner->LoadPlaylist(plPath);
                return wxDragCopy;
            }
        } else if (fmt == GetTracksDataFormat()) {
            auto payload = m_tracksObj->GetPayload();
            if (!payload.trackPaths.empty() && payload.sourceId != m_owner->m_paneId) {
                const MusicLibrary* lib = m_owner->m_callbacks.getLibrary ? m_owner->m_callbacks.getLibrary() : nullptr;
                std::vector<TrackInfo> tracks;
                for (const auto& p : payload.trackPaths) {
                    tracks.push_back(lib ? lib->ResolveTrack(p) : ReadTrackMetadata(p));
                }
                m_owner->AppendTracks(tracks);
                return defResult == wxDragMove ? wxDragMove : wxDragCopy;
            }
        }
        return wxDragNone;
    }

private:
    PlaylistPane* m_owner;
    PlaylistDataObject* m_playlistObj = nullptr;
    TracksDataObject* m_tracksObj = nullptr;
};

// ---------------- PlaylistPane ----------------

PlaylistPane::PlaylistPane(wxWindow* parent, std::string paneId, Callbacks callbacks)
    : wxPanel(parent, wxID_ANY)
    , m_paneId(std::move(paneId))
    , m_callbacks(std::move(callbacks)) {
    auto* mainSizer = new wxBoxSizer(wxVERTICAL);

    // Top bar: playlist name (+ '*' when modified) on left; Save and Close buttons on top-right
    m_headerPanel = new wxPanel(this, wxID_ANY);
    auto* headerSizer = new wxBoxSizer(wxHORIZONTAL);

    m_titleLabel = new wxStaticText(
        m_headerPanel, wxID_ANY, wxS("No playlist loaded"),
        wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    wxFont titleFont = m_titleLabel->GetFont();
    titleFont.MakeBold();
    m_titleLabel->SetFont(titleFont);

    m_saveBtn = new wxButton(m_headerPanel, wxID_ANY, wxS("Save"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    m_closeBtn = new wxButton(m_headerPanel, wxID_ANY, wxS("Close"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);

    headerSizer->Add(m_titleLabel, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 8);
    headerSizer->Add(m_saveBtn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    headerSizer->Add(m_closeBtn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    m_headerPanel->SetSizer(headerSizer);

    mainSizer->Add(m_headerPanel, 0, wxEXPAND | wxTOP | wxBOTTOM, 4);
    mainSizer->Add(new wxStaticLine(this, wxID_ANY), 0, wxEXPAND);

    // Playlist track list view (multi-selection supported)
    m_listCtrl = new wxListCtrl(
        this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxLC_REPORT | wxBORDER_NONE);
    m_listCtrl->AppendColumn(wxS("#"), wxLIST_FORMAT_RIGHT, 38);
    m_listCtrl->AppendColumn(wxS("Title"), wxLIST_FORMAT_LEFT, 190);
    m_listCtrl->AppendColumn(wxS("Artist"), wxLIST_FORMAT_LEFT, 130);
    m_listCtrl->AppendColumn(wxS("Album"), wxLIST_FORMAT_LEFT, 130);
    m_listCtrl->AppendColumn(wxS("Time"), wxLIST_FORMAT_RIGHT, 52);

    mainSizer->Add(m_listCtrl, 1, wxEXPAND);
    SetSizer(mainSizer);
    SetMinSize(wxSize(220, 180));

    // Attach drop targets
    m_listCtrl->SetDropTarget(new ListDropTarget(this));
    m_headerPanel->SetDropTarget(new PaneDropTarget(this));
    SetDropTarget(new PaneDropTarget(this));

    // Bind events
    m_saveBtn->Bind(wxEVT_BUTTON, &PlaylistPane::OnSaveButton, this);
    m_closeBtn->Bind(wxEVT_BUTTON, &PlaylistPane::OnCloseButton, this);

    m_listCtrl->Bind(wxEVT_SIZE, &PlaylistPane::OnListSize, this);
    m_listCtrl->Bind(wxEVT_LIST_ITEM_SELECTED, &PlaylistPane::OnListItemSelected, this);
    m_listCtrl->Bind(wxEVT_LIST_ITEM_DESELECTED, &PlaylistPane::OnListItemSelected, this);
    m_listCtrl->Bind(wxEVT_LIST_BEGIN_DRAG, &PlaylistPane::OnListBeginDrag, this);
    m_listCtrl->Bind(wxEVT_KEY_DOWN, &PlaylistPane::OnListKeyDown, this);
    m_listCtrl->Bind(wxEVT_CONTEXT_MENU, &PlaylistPane::OnListContextMenu, this);
    m_listCtrl->Bind(wxEVT_SET_FOCUS, &PlaylistPane::OnChildFocus, this);

    UpdateHeader();
}

void PlaylistPane::UpdateHeader() {
    if (!m_hasPlaylist) {
        m_titleLabel->SetLabel(wxS("No playlist loaded"));
        m_titleLabel->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
        m_titleLabel->SetToolTip(wxS("Drag a playlist from the Playlists tab or tracks from the Library here"));
        m_saveBtn->Enable(false);
        m_closeBtn->Enable(false);
    } else {
        std::string display = m_playlist.name.empty() ? "Untitled" : m_playlist.name;
        if (m_dirty) {
            display += "*";
        }
        m_titleLabel->SetLabel(wxString::FromUTF8(display));
        m_titleLabel->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
        if (m_playlist.HasFile()) {
            m_titleLabel->SetToolTip(wxString::FromUTF8(PathToUtf8(m_playlist.filePath)));
        } else {
            m_titleLabel->SetToolTip(wxS("Unsaved playlist"));
        }
        m_saveBtn->Enable(m_dirty || !m_playlist.HasFile());
        m_closeBtn->Enable(true);
    }
    m_headerPanel->Layout();
}

void PlaylistPane::RebuildListView(const std::vector<size_t>& indicesToSelect) {
    m_suppressSelEvents = true;
    m_listCtrl->Freeze();
    m_listCtrl->DeleteAllItems();

    if (m_hasPlaylist) {
        for (size_t i = 0; i < m_playlist.tracks.size(); ++i) {
            const TrackInfo& t = m_playlist.tracks[i];
            long row = m_listCtrl->InsertItem(static_cast<long>(i), wxString::Format(wxS("%zu"), i + 1));
            m_listCtrl->SetItem(row, 1, wxString::FromUTF8(t.EffectiveTitle()));
            m_listCtrl->SetItem(row, 2, wxString::FromUTF8(t.EffectiveArtist()));
            m_listCtrl->SetItem(row, 3, wxString::FromUTF8(t.EffectiveAlbum()));
            m_listCtrl->SetItem(row, 4, wxString::FromUTF8(t.FormattedDuration()));
        }

        for (size_t idx : indicesToSelect) {
            if (idx < m_playlist.tracks.size()) {
                m_listCtrl->SetItemState(static_cast<long>(idx), wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
            }
        }
        if (!indicesToSelect.empty() && indicesToSelect.front() < m_playlist.tracks.size()) {
            long first = static_cast<long>(indicesToSelect.front());
            m_listCtrl->SetItemState(first, wxLIST_STATE_FOCUSED, wxLIST_STATE_FOCUSED);
            m_listCtrl->EnsureVisible(first);
        }
    }

    m_listCtrl->Thaw();
    m_suppressSelEvents = false;
    NotifySelectionChanged();
}

void PlaylistPane::ResizeListColumns() {
    const int totalW = m_listCtrl->GetClientSize().GetWidth();
    if (totalW <= 160) return;

    const int numW = 36;
    const int timeW = 54;
    const int rem = std::max(120, totalW - numW - timeW - 4);
    const int titleW = (rem * 44) / 100;
    const int artistW = (rem * 28) / 100;
    const int albumW = std::max(40, rem - titleW - artistW);

    m_listCtrl->SetColumnWidth(0, numW);
    m_listCtrl->SetColumnWidth(1, titleW);
    m_listCtrl->SetColumnWidth(2, artistW);
    m_listCtrl->SetColumnWidth(3, albumW);
    m_listCtrl->SetColumnWidth(4, timeW);
}

bool PlaylistPane::ConfirmSaveIfDirty() {
    if (!m_hasPlaylist || !m_dirty) {
        return true;
    }

    std::string display = m_playlist.name.empty() ? "Untitled" : m_playlist.name;
    int ans = wxMessageBox(
        wxString::Format(wxS("Playlist \"%s\" has unsaved changes. Save before closing?"),
                         wxString::FromUTF8(display)),
        wxS("Unsaved Changes"),
        wxYES_NO | wxCANCEL | wxICON_QUESTION,
        this);

    if (ans == wxCANCEL) {
        return false;
    }
    if (ans == wxYES) {
        return SavePlaylist();
    }
    return true;
}

bool PlaylistPane::LoadPlaylist(const fs::path& filePath) {
    if (!ConfirmSaveIfDirty()) {
        return false;
    }

    const MusicLibrary* lib = m_callbacks.getLibrary ? m_callbacks.getLibrary() : nullptr;
    PlaylistData loaded;
    std::string error;
    if (!LoadM3u8Playlist(filePath, lib, loaded, &error)) {
        wxMessageBox(wxString::FromUTF8(error), wxS("Failed to Load Playlist"),
                     wxOK | wxICON_ERROR, this);
        return false;
    }

    m_playlist = std::move(loaded);
    m_hasPlaylist = true;
    m_dirty = false;
    m_generation = 0;
    m_savedGeneration = 0;
    m_undoStack.clear();
    m_redoStack.clear();

    UpdateHeader();
    RebuildListView();
    m_listCtrl->SetFocus();
    return true;
}

bool PlaylistPane::CreateNewPlaylist(const std::string& initialName) {
    if (!ConfirmSaveIfDirty()) {
        return false;
    }

    m_playlist = PlaylistData{};
    m_playlist.name = initialName.empty() ? "Untitled" : initialName;
    m_hasPlaylist = true;
    m_dirty = true;
    m_generation = 1;
    m_savedGeneration = 0;
    m_undoStack.clear();
    m_redoStack.clear();

    UpdateHeader();
    RebuildListView();
    m_listCtrl->SetFocus();
    return true;
}

bool PlaylistPane::SavePlaylist() {
    if (!m_hasPlaylist) return false;
    if (!m_playlist.HasFile()) {
        return SavePlaylistAs();
    }

    std::string error;
    if (!SaveM3u8Playlist(m_playlist, m_playlist.filePath, &error)) {
        wxMessageBox(wxString::FromUTF8(error), wxS("Save Failed"),
                     wxOK | wxICON_ERROR, this);
        return false;
    }

    m_dirty = false;
    m_savedGeneration = m_generation;
    UpdateHeader();
    if (m_callbacks.onPlaylistSaved) {
        m_callbacks.onPlaylistSaved(m_playlist.filePath);
    }
    return true;
}

bool PlaylistPane::SavePlaylistAs() {
    if (!m_hasPlaylist) return false;

    fs::path defaultDir = m_callbacks.getDefaultSaveDir ? m_callbacks.getDefaultSaveDir() : fs::path();
    if (m_playlist.HasFile()) {
        defaultDir = m_playlist.filePath.parent_path();
    }

    wxString defaultFile = wxString::FromUTF8((m_playlist.name.empty() ? "Untitled" : m_playlist.name) + ".m3u8");
    wxFileDialog dlg(
        this,
        wxS("Save Playlist As"),
        wxString::FromUTF8(PathToUtf8(defaultDir)),
        defaultFile,
        wxS("M3U8 Playlists (*.m3u8)|*.m3u8"),
        wxFD_SAVE | wxFD_OVERWRITE_PROMPT);

    if (dlg.ShowModal() != wxID_OK) {
        return false;
    }

    fs::path chosen = Utf8ToPath(std::string(dlg.GetPath().ToUTF8()));
    if (ToLowerAscii(PathToUtf8(chosen.extension())) != ".m3u8") {
        chosen += ".m3u8";
    }

    std::string error;
    if (!SaveM3u8Playlist(m_playlist, chosen, &error)) {
        wxMessageBox(wxString::FromUTF8(error), wxS("Save Failed"),
                     wxOK | wxICON_ERROR, this);
        return false;
    }

    m_playlist.filePath = chosen;
    m_playlist.name = PathToUtf8(chosen.stem());
    m_dirty = false;
    m_savedGeneration = m_generation;
    UpdateHeader();
    if (m_callbacks.onPlaylistSaved) {
        m_callbacks.onPlaylistSaved(m_playlist.filePath);
    }
    return true;
}

bool PlaylistPane::ClosePlaylist() {
    if (!m_hasPlaylist) return true;
    if (!ConfirmSaveIfDirty()) {
        return false;
    }

    m_playlist = PlaylistData{};
    m_hasPlaylist = false;
    m_dirty = false;
    m_generation = 0;
    m_savedGeneration = 0;
    m_undoStack.clear();
    m_redoStack.clear();

    UpdateHeader();
    RebuildListView();
    return true;
}

void PlaylistPane::NotifyPlaylistRenamed(const fs::path& oldPath, const fs::path& newPath) {
    if (m_hasPlaylist && m_playlist.HasFile() &&
        MakePathLookupKey(m_playlist.filePath) == MakePathLookupKey(oldPath)) {
        m_playlist.filePath = newPath;
        m_playlist.name = PathToUtf8(newPath.stem());
        UpdateHeader();
    }
}

void PlaylistPane::NotifyPlaylistDeleted(const fs::path& deletedPath) {
    if (m_hasPlaylist && m_playlist.HasFile() &&
        MakePathLookupKey(m_playlist.filePath) == MakePathLookupKey(deletedPath)) {
        m_playlist.filePath.clear();
        m_dirty = true;
        UpdateHeader();
    }
}

void PlaylistPane::RefreshMetadataFromLibrary() {
    if (!m_hasPlaylist || !m_callbacks.getLibrary) return;
    const MusicLibrary* lib = m_callbacks.getLibrary();
    if (!lib) return;

    auto selected = GetSelectedIndices();
    for (auto& track : m_playlist.tracks) {
        if (const TrackInfo* updated = lib->FindTrackByPath(track.filePath)) {
            track = *updated;
        }
    }
    RebuildListView(selected);
}

void PlaylistPane::PushUndoState() {
    m_undoStack.push_back(UndoSnapshot{m_playlist.tracks, m_generation});
    if (m_undoStack.size() > kMaxUndoDepth) {
        m_undoStack.erase(m_undoStack.begin());
    }
    m_redoStack.clear();
}

void PlaylistPane::ApplyMutation(std::vector<TrackInfo> newTracks, const std::vector<size_t>& selectIndices) {
    PushUndoState();
    m_playlist.tracks = std::move(newTracks);
    ++m_generation;
    m_dirty = (!m_playlist.HasFile()) || (m_generation != m_savedGeneration);
    UpdateHeader();
    RebuildListView(selectIndices);
}

void PlaylistPane::InsertTracksAt(size_t insertIndex, const std::vector<TrackInfo>& tracks) {
    if (tracks.empty()) return;

    if (!m_hasPlaylist) {
        m_playlist = PlaylistData{};
        m_playlist.name = "Untitled";
        m_hasPlaylist = true;
        m_dirty = true;
        m_generation = 0;
        m_savedGeneration = static_cast<uint64_t>(-1);
        m_undoStack.clear();
        m_redoStack.clear();
    }

    size_t idx = std::min(insertIndex, m_playlist.tracks.size());
    std::vector<TrackInfo> next = m_playlist.tracks;
    next.insert(next.begin() + static_cast<std::ptrdiff_t>(idx), tracks.begin(), tracks.end());

    std::vector<size_t> newSel;
    newSel.reserve(tracks.size());
    for (size_t i = 0; i < tracks.size(); ++i) {
        newSel.push_back(idx + i);
    }
    ApplyMutation(std::move(next), newSel);
    m_listCtrl->SetFocus();
}

void PlaylistPane::AppendTracks(const std::vector<TrackInfo>& tracks) {
    InsertTracksAt(m_playlist.tracks.size(), tracks);
}

void PlaylistPane::MoveTracksWithinPane(const std::vector<size_t>& sourceIndices, size_t targetInsertIndex) {
    if (!m_hasPlaylist || sourceIndices.empty()) return;

    std::vector<size_t> sorted = sourceIndices;
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

    // Filter valid indices
    std::vector<size_t> valid;
    for (size_t i : sorted) {
        if (i < m_playlist.tracks.size()) valid.push_back(i);
    }
    if (valid.empty()) return;

    size_t adjustedTarget = std::min(targetInsertIndex, m_playlist.tracks.size());
    size_t removedBeforeTarget = 0;
    for (size_t i : valid) {
        if (i < adjustedTarget) {
            ++removedBeforeTarget;
        }
    }
    adjustedTarget -= removedBeforeTarget;

    // Check if order would actually change
    std::vector<TrackInfo> moved;
    moved.reserve(valid.size());
    std::unordered_set<size_t> movedSet(valid.begin(), valid.end());

    std::vector<TrackInfo> remaining;
    remaining.reserve(m_playlist.tracks.size() - valid.size());
    for (size_t i = 0; i < m_playlist.tracks.size(); ++i) {
        if (movedSet.count(i)) {
            moved.push_back(m_playlist.tracks[i]);
        } else {
            remaining.push_back(m_playlist.tracks[i]);
        }
    }

    remaining.insert(remaining.begin() + static_cast<std::ptrdiff_t>(adjustedTarget),
                     moved.begin(), moved.end());

    // Check no-op
    bool changed = false;
    for (size_t i = 0; i < remaining.size(); ++i) {
        if (remaining[i].filePath != m_playlist.tracks[i].filePath) {
            changed = true;
            break;
        }
    }
    if (!changed) return;

    std::vector<size_t> newSel;
    newSel.reserve(moved.size());
    for (size_t i = 0; i < moved.size(); ++i) {
        newSel.push_back(adjustedTarget + i);
    }
    ApplyMutation(std::move(remaining), newSel);
}

void PlaylistPane::RemoveIndices(const std::vector<size_t>& indices) {
    if (!m_hasPlaylist || indices.empty()) return;

    std::unordered_set<size_t> toRemove;
    size_t firstRemoved = m_playlist.tracks.size();
    for (size_t i : indices) {
        if (i < m_playlist.tracks.size()) {
            toRemove.insert(i);
            firstRemoved = std::min(firstRemoved, i);
        }
    }
    if (toRemove.empty()) return;

    std::vector<TrackInfo> next;
    next.reserve(m_playlist.tracks.size() - toRemove.size());
    for (size_t i = 0; i < m_playlist.tracks.size(); ++i) {
        if (!toRemove.count(i)) {
            next.push_back(m_playlist.tracks[i]);
        }
    }

    std::vector<size_t> nextSel;
    if (!next.empty()) {
        nextSel.push_back(std::min(firstRemoved, next.size() - 1));
    }
    ApplyMutation(std::move(next), nextSel);
}

void PlaylistPane::DeleteSelected() {
    auto indices = GetSelectedIndices();
    if (!indices.empty()) {
        RemoveIndices(indices);
    }
}

void PlaylistPane::CopySelected() const {
    auto tracks = GetSelectedTracks();
    if (!tracks.empty()) {
        CopyTracksToClipboard(tracks);
    }
}

void PlaylistPane::CutSelected() {
    auto indices = GetSelectedIndices();
    if (indices.empty()) return;

    std::vector<TrackInfo> tracks;
    tracks.reserve(indices.size());
    for (size_t idx : indices) {
        if (idx < m_playlist.tracks.size()) {
            tracks.push_back(m_playlist.tracks[idx]);
        }
    }
    if (CopyTracksToClipboard(tracks)) {
        RemoveIndices(indices);
    }
}

void PlaylistPane::Paste() {
    std::vector<fs::path> paths;
    if (!ReadTracksFromClipboard(paths) || paths.empty()) {
        return;
    }

    const MusicLibrary* lib = m_callbacks.getLibrary ? m_callbacks.getLibrary() : nullptr;
    std::vector<TrackInfo> tracks;
    tracks.reserve(paths.size());
    for (const auto& p : paths) {
        tracks.push_back(lib ? lib->ResolveTrack(p) : ReadTrackMetadata(p));
    }

    size_t insertIdx = m_playlist.tracks.size();
    auto sel = GetSelectedIndices();
    if (!sel.empty()) {
        insertIdx = sel.back() + 1;
    }
    InsertTracksAt(insertIdx, tracks);
}

void PlaylistPane::SelectAll() {
    if (!m_hasPlaylist || m_playlist.tracks.empty()) return;
    m_suppressSelEvents = true;
    for (long i = 0; i < m_listCtrl->GetItemCount(); ++i) {
        m_listCtrl->SetItemState(i, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
    }
    m_suppressSelEvents = false;
    NotifySelectionChanged();
}

void PlaylistPane::MoveSelectedBy(int delta) {
    if (!m_hasPlaylist || delta == 0) return;
    auto sel = GetSelectedIndices();
    if (sel.empty()) return;

    if (delta < 0) {
        if (sel.front() == 0) return;
        MoveTracksWithinPane(sel, sel.front() - 1);
    } else {
        if (sel.back() + 1 >= m_playlist.tracks.size()) return;
        MoveTracksWithinPane(sel, sel.back() + 2);
    }
}

void PlaylistPane::Undo() {
    if (!m_hasPlaylist || m_undoStack.empty()) return;
    m_redoStack.push_back(UndoSnapshot{m_playlist.tracks, m_generation});
    auto snap = std::move(m_undoStack.back());
    m_undoStack.pop_back();

    m_playlist.tracks = std::move(snap.tracks);
    m_generation = snap.generation;
    m_dirty = (!m_playlist.HasFile()) || (m_generation != m_savedGeneration);
    UpdateHeader();
    RebuildListView();
}

void PlaylistPane::Redo() {
    if (!m_hasPlaylist || m_redoStack.empty()) return;
    m_undoStack.push_back(UndoSnapshot{m_playlist.tracks, m_generation});
    auto snap = std::move(m_redoStack.back());
    m_redoStack.pop_back();

    m_playlist.tracks = std::move(snap.tracks);
    m_generation = snap.generation;
    m_dirty = (!m_playlist.HasFile()) || (m_generation != m_savedGeneration);
    UpdateHeader();
    RebuildListView();
}

bool PlaylistPane::ContainsFocus() const {
    wxWindow* focused = wxWindow::FindFocus();
    while (focused) {
        if (focused == this) return true;
        focused = focused->GetParent();
    }
    return false;
}

std::vector<size_t> PlaylistPane::GetSelectedIndices() const {
    std::vector<size_t> indices;
    if (!m_hasPlaylist) return indices;

    long item = -1;
    while ((item = m_listCtrl->GetNextItem(item, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED)) != -1) {
        if (static_cast<size_t>(item) < m_playlist.tracks.size()) {
            indices.push_back(static_cast<size_t>(item));
        }
    }
    return indices;
}

std::vector<TrackInfo> PlaylistPane::GetSelectedTracks() const {
    std::vector<TrackInfo> tracks;
    auto indices = GetSelectedIndices();
    tracks.reserve(indices.size());
    for (size_t idx : indices) {
        tracks.push_back(m_playlist.tracks[idx]);
    }
    return tracks;
}

void PlaylistPane::NotifySelectionChanged() {
    if (m_suppressSelEvents) return;
    if (m_callbacks.onTracksSelected) {
        m_callbacks.onTracksSelected(GetSelectedTracks());
    }
}

size_t PlaylistPane::ComputeDropIndex(const wxPoint& listClientPt) const {
    const int count = m_listCtrl->GetItemCount();
    if (count <= 0) {
        return 0;
    }

    int flags = 0;
    long hit = m_listCtrl->HitTest(listClientPt, flags);
    if (hit != wxNOT_FOUND) {
        wxRect rect;
        if (m_listCtrl->GetItemRect(hit, rect, wxLIST_RECT_BOUNDS)) {
            if (listClientPt.y < rect.GetTop() + rect.GetHeight() / 2) {
                return static_cast<size_t>(hit);
            }
            return static_cast<size_t>(hit + 1);
        }
        return static_cast<size_t>(hit);
    }

    long topItem = m_listCtrl->GetTopItem();
    if (topItem >= 0 && topItem < count) {
        wxRect topRect;
        if (m_listCtrl->GetItemRect(topItem, topRect, wxLIST_RECT_BOUNDS) &&
            listClientPt.y < topRect.GetTop()) {
            return static_cast<size_t>(topItem);
        }
    }
    return static_cast<size_t>(count);
}

void PlaylistPane::DrawDropIndicator(long insertIndex) {
    if (insertIndex == m_currentDropIndex) {
        return;
    }
    ClearDropIndicator();
    m_currentDropIndex = insertIndex;

    const int count = m_listCtrl->GetItemCount();
    const wxSize sz = m_listCtrl->GetClientSize();
    int y = 24; // fallback near top below column header

    if (count == 0) {
        y = 26;
    } else if (insertIndex >= count) {
        wxRect rect;
        if (m_listCtrl->GetItemRect(count - 1, rect, wxLIST_RECT_BOUNDS)) {
            y = rect.GetBottom();
        }
    } else {
        wxRect rect;
        if (m_listCtrl->GetItemRect(insertIndex, rect, wxLIST_RECT_BOUNDS)) {
            y = rect.GetTop();
        }
    }

    y = std::clamp(y, 2, std::max(2, sz.y - 3));

    wxClientDC dc(m_listCtrl);
    wxDCOverlay overlayDC(m_dropOverlay, &dc);
    overlayDC.Clear();

    wxColour accent = wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHT);
    dc.SetPen(wxPen(accent, 2));
    dc.SetBrush(wxBrush(accent));
    dc.DrawLine(4, y, std::max(8, sz.x - 4), y);

    // Small left and right endpoint triangles/dots for clarity
    dc.DrawRectangle(2, y - 3, 4, 7);
    dc.DrawRectangle(std::max(6, sz.x - 6), y - 3, 4, 7);
}

void PlaylistPane::ClearDropIndicator() {
    if (m_currentDropIndex == -1) {
        return;
    }
    {
        wxClientDC dc(m_listCtrl);
        wxDCOverlay overlayDC(m_dropOverlay, &dc);
        overlayDC.Clear();
    }
    m_dropOverlay.Reset();
    m_currentDropIndex = -1;
}

void PlaylistPane::OnSaveButton(wxCommandEvent& /*event*/) {
    SavePlaylist();
}

void PlaylistPane::OnCloseButton(wxCommandEvent& /*event*/) {
    ClosePlaylist();
}

void PlaylistPane::OnListSize(wxSizeEvent& event) {
    ResizeListColumns();
    event.Skip();
}

void PlaylistPane::OnListItemSelected(wxListEvent& event) {
    event.Skip();
    if (m_callbacks.onPaneFocused) {
        m_callbacks.onPaneFocused(this);
    }
    NotifySelectionChanged();
}

void PlaylistPane::OnChildFocus(wxFocusEvent& event) {
    event.Skip();
    if (m_callbacks.onPaneFocused) {
        m_callbacks.onPaneFocused(this);
    }
    NotifySelectionChanged();
}

void PlaylistPane::OnListBeginDrag(wxListEvent& event) {
    if (!m_hasPlaylist) return;
    long idx = event.GetIndex();
    if (idx < 0 || static_cast<size_t>(idx) >= m_playlist.tracks.size()) return;

    if ((m_listCtrl->GetItemState(idx, wxLIST_STATE_SELECTED) & wxLIST_STATE_SELECTED) == 0) {
        m_suppressSelEvents = true;
        long item = -1;
        while ((item = m_listCtrl->GetNextItem(item, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED)) != -1) {
            m_listCtrl->SetItemState(item, 0, wxLIST_STATE_SELECTED);
        }
        m_listCtrl->SetItemState(idx, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                                 wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
        m_suppressSelEvents = false;
        NotifySelectionChanged();
    }

    auto indices = GetSelectedIndices();
    if (indices.empty()) return;

    TrackTransferPayload payload;
    payload.sourceId = m_paneId;
    payload.sourceIndices = indices;
    payload.trackPaths.reserve(indices.size());
    for (size_t i : indices) {
        payload.trackPaths.push_back(m_playlist.tracks[i].filePath);
    }

    TracksDataObject dataObj(payload);

    auto& dragState = GetActiveDragState();
    dragState.kind = ActiveDragKind::Tracks;
    dragState.sourceId = m_paneId;

    wxDropSource dragSource(dataObj, m_listCtrl);
    dragSource.DoDragDrop(wxDrag_AllowMove);

    dragState.kind = ActiveDragKind::None;
    dragState.sourceId.clear();
}

void PlaylistPane::OnListKeyDown(wxKeyEvent& event) {
    const int code = event.GetKeyCode();
    if (code == WXK_DELETE || code == WXK_BACK) {
        DeleteSelected();
        return;
    }
    if (event.ControlDown()) {
        if (code == 'C') {
            CopySelected();
            return;
        }
        if (code == 'X') {
            CutSelected();
            return;
        }
        if (code == 'V') {
            Paste();
            return;
        }
        if (code == 'A') {
            SelectAll();
            return;
        }
        if (code == 'Z') {
            if (event.ShiftDown()) Redo();
            else Undo();
            return;
        }
        if (code == 'Y') {
            Redo();
            return;
        }
        if (code == 'S') {
            if (event.ShiftDown()) SavePlaylistAs();
            else SavePlaylist();
            return;
        }
    }
    event.Skip();
}

void PlaylistPane::OnListContextMenu(wxContextMenuEvent& /*event*/) {
    auto sel = GetSelectedIndices();
    bool hasSel = !sel.empty();
    bool canPaste = ClipboardHasTracks();

    wxMenu menu;
    menu.Append(ID_PANE_CUT, wxS("Cut\tCtrl+X"))->Enable(hasSel);
    menu.Append(ID_PANE_COPY, wxS("Copy\tCtrl+C"))->Enable(hasSel);
    menu.Append(ID_PANE_PASTE, wxS("Paste\tCtrl+V"))->Enable(canPaste);
    menu.Append(ID_PANE_DELETE, wxS("Delete\tDel"))->Enable(hasSel);
    menu.AppendSeparator();
    menu.Append(ID_PANE_MOVE_UP, wxS("Move Up"))->Enable(hasSel && sel.front() > 0);
    menu.Append(ID_PANE_MOVE_DOWN, wxS("Move Down"))
        ->Enable(hasSel && m_hasPlaylist && sel.back() + 1 < m_playlist.tracks.size());
    menu.AppendSeparator();
    menu.Append(ID_PANE_SELECT_ALL, wxS("Select All\tCtrl+A"))
        ->Enable(m_hasPlaylist && !m_playlist.tracks.empty());
    menu.AppendSeparator();
    menu.Append(ID_PANE_UNDO, wxS("Undo\tCtrl+Z"))->Enable(CanUndo());
    menu.Append(ID_PANE_REDO, wxS("Redo\tCtrl+Y"))->Enable(CanRedo());

    int chosen = GetPopupMenuSelectionFromUser(menu);
    switch (chosen) {
    case ID_PANE_CUT: CutSelected(); break;
    case ID_PANE_COPY: CopySelected(); break;
    case ID_PANE_PASTE: Paste(); break;
    case ID_PANE_DELETE: DeleteSelected(); break;
    case ID_PANE_MOVE_UP: MoveSelectedBy(-1); break;
    case ID_PANE_MOVE_DOWN: MoveSelectedBy(1); break;
    case ID_PANE_SELECT_ALL: SelectAll(); break;
    case ID_PANE_UNDO: Undo(); break;
    case ID_PANE_REDO: Redo(); break;
    default: break;
    }
}

} // namespace musync
