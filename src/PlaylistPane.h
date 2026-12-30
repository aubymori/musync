#pragma once

#include "MusicLibrary.h"
#include "Playlist.h"

#include <wx/button.h>
#include <wx/listctrl.h>
#include <wx/overlay.h>
#include <wx/panel.h>
#include <wx/stattext.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace musync {

class PlaylistPane : public wxPanel {
public:
    struct Callbacks {
        std::function<const MusicLibrary*()> getLibrary;
        std::function<std::filesystem::path()> getDefaultSaveDir;
        std::function<void(const std::vector<TrackInfo>&)> onTracksSelected;
        std::function<void(PlaylistPane*)> onPaneFocused;
        std::function<void(const std::filesystem::path&)> onPlaylistSaved;
        std::function<void(const std::string& sourcePaneId, const std::vector<size_t>& indices)> onRemoveMovedFromPane;
    };

    PlaylistPane(wxWindow* parent, std::string paneId, Callbacks callbacks);

    const std::string& PaneId() const { return m_paneId; }
    bool HasPlaylist() const { return m_hasPlaylist; }
    bool IsDirty() const { return m_dirty; }
    const PlaylistData& CurrentPlaylist() const { return m_playlist; }

    // Playlist lifecycle
    bool LoadPlaylist(const std::filesystem::path& filePath);
    bool CreateNewPlaylist(const std::string& initialName = "Untitled");
    bool SavePlaylist();
    bool SavePlaylistAs();
    bool ClosePlaylist();
    bool ConfirmSaveIfDirty(); // Returns true if safe to proceed, false if user cancelled

    // Handle external filesystem rename/delete notifications
    void NotifyPlaylistRenamed(const std::filesystem::path& oldPath, const std::filesystem::path& newPath);
    void NotifyPlaylistDeleted(const std::filesystem::path& deletedPath);

    // Track editing commands
    void InsertTracksAt(size_t insertIndex, const std::vector<TrackInfo>& tracks);
    void AppendTracks(const std::vector<TrackInfo>& tracks);
    void MoveTracksWithinPane(const std::vector<size_t>& sourceIndices, size_t targetInsertIndex);
    void RemoveIndices(const std::vector<size_t>& indices);

    void DeleteSelected();
    void CopySelected() const;
    void CutSelected();
    void Paste();
    void SelectAll();
    void MoveSelectedBy(int delta);
    void Undo();
    void Redo();
    bool CanUndo() const { return !m_undoStack.empty(); }
    bool CanRedo() const { return !m_redoStack.empty(); }

    bool ContainsFocus() const;
    std::vector<TrackInfo> GetSelectedTracks() const;
    std::vector<size_t> GetSelectedIndices() const;

    // Refresh metadata display after library re-scan
    void RefreshMetadataFromLibrary();

private:
    class ListDropTarget;
    class PaneDropTarget;

    struct UndoSnapshot {
        std::vector<TrackInfo> tracks;
        uint64_t generation = 0;
    };

    void UpdateHeader();
    void RebuildListView(const std::vector<size_t>& indicesToSelect = {});
    void ResizeListColumns();
    void PushUndoState();
    void ApplyMutation(std::vector<TrackInfo> newTracks, const std::vector<size_t>& selectIndices);
    void NotifySelectionChanged();

    size_t ComputeDropIndex(const wxPoint& listClientPt) const;
    void DrawDropIndicator(long insertIndex);
    void ClearDropIndicator();

    void OnSaveButton(wxCommandEvent& event);
    void OnCloseButton(wxCommandEvent& event);
    void OnListSize(wxSizeEvent& event);
    void OnListItemSelected(wxListEvent& event);
    void OnListBeginDrag(wxListEvent& event);
    void OnListKeyDown(wxKeyEvent& event);
    void OnListContextMenu(wxContextMenuEvent& event);
    void OnChildFocus(wxFocusEvent& event);

    std::string m_paneId;
    Callbacks m_callbacks;

    bool m_hasPlaylist = false;
    bool m_dirty = false;
    PlaylistData m_playlist;

    uint64_t m_generation = 0;
    uint64_t m_savedGeneration = 0;
    std::vector<UndoSnapshot> m_undoStack;
    std::vector<UndoSnapshot> m_redoStack;

    wxPanel* m_headerPanel = nullptr;
    wxStaticText* m_titleLabel = nullptr;
    wxButton* m_saveBtn = nullptr;
    wxButton* m_closeBtn = nullptr;
    wxListCtrl* m_listCtrl = nullptr;

    wxOverlay m_dropOverlay;
    long m_currentDropIndex = -1;
    bool m_suppressSelEvents = false;
};

} // namespace musync
