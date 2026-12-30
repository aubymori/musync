#pragma once

#include "MusicLibrary.h"

#include <wx/listctrl.h>
#include <wx/notebook.h>
#include <wx/panel.h>
#include <wx/treectrl.h>

#include <filesystem>
#include <functional>
#include <vector>

namespace musync {

// Shared drag state hint so drop targets know what is being dragged during OnDragOver.
enum class ActiveDragKind {
    None,
    Playlist,
    Tracks
};

struct ActiveDragState {
    ActiveDragKind kind = ActiveDragKind::None;
    std::string sourceId;
};

ActiveDragState& GetActiveDragState();

// Bottom-left pane: wxNotebook with "Playlists" list view and "Library" tree view.
class LibraryBrowserPanel : public wxPanel {
public:
    struct Callbacks {
        std::function<void(const std::vector<TrackInfo>&)> onTracksSelected;
        std::function<void(const std::filesystem::path&, int targetPane)> onLoadPlaylist; // targetPane: -1 auto, 0 left, 1 right
        std::function<void(const std::vector<TrackInfo>&, int targetPane)> onAddTracksToPane;
        std::function<void()> onRequestNewPlaylist;
        std::function<void()> onRequestRefresh;
        std::function<void(const std::filesystem::path&)> onPlaylistDeleted;
        std::function<void(const std::filesystem::path&, const std::filesystem::path&)> onPlaylistRenamed;
#ifdef _WIN32
        std::function<void(const std::filesystem::path&)> onImportToFoobar2000;
#endif
    };

    LibraryBrowserPanel(wxWindow* parent, Callbacks callbacks);

    void SetLibrary(const MusicLibrary* library);
    void RefreshPlaylistsView();

    bool HasLibraryFocus() const;
    std::vector<TrackInfo> GetSelectedLibraryTracks() const;
    bool CopySelectedLibraryTracks() const;

private:
    enum class TreeNodeKind {
        Root,
        Artist,
        Album,
        Track
    };

    class LibraryTreeData : public wxTreeItemData {
    public:
        TreeNodeKind kind = TreeNodeKind::Root;
        size_t artistIndex = 0;
        size_t albumIndex = 0;
        size_t trackIndex = 0;
    };

    void PopulatePlaylists();
    void PopulateLibraryTree();
    void ResizePlaylistColumns();

    void OnPlaylistsSize(wxSizeEvent& event);
    void OnPlaylistBeginDrag(wxListEvent& event);
    void OnPlaylistActivated(wxListEvent& event);
    void OnPlaylistContextMenu(wxContextMenuEvent& event);

    void OnTreeSelChanged(wxTreeEvent& event);
    void OnTreeBeginDrag(wxTreeEvent& event);
    void OnTreeContextMenu(wxContextMenuEvent& event);
    void OnTreeSetFocus(wxFocusEvent& event);
    void OnNotebookPageChanged(wxBookCtrlEvent& event);

    std::vector<TrackInfo> CollectTracksForTreeItems(const wxArrayTreeItemIds& items) const;
    void RenameSelectedPlaylist();
    void DeleteSelectedPlaylist();

    const MusicLibrary* m_library = nullptr;
    Callbacks m_callbacks;

    wxNotebook* m_notebook = nullptr;
    wxListCtrl* m_playlistsList = nullptr;
    wxTreeCtrl* m_libraryTree = nullptr;
    bool m_populatingTree = false;
};

} // namespace musync
