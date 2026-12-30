#include "LibraryBrowserPanel.h"
#include "DragDropData.h"
#include "PlatformPaths.h"

#include <wx/dnd.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/textdlg.h>

#include <algorithm>
#include <unordered_set>

namespace musync {

namespace fs = std::filesystem;

namespace {

enum {
    ID_PL_OPEN_LEFT = wxID_HIGHEST + 100,
    ID_PL_OPEN_RIGHT,
#ifdef _WIN32
    ID_PL_IMPORT_FOOBAR2000,
#endif
    ID_PL_NEW,
    ID_PL_RENAME,
    ID_PL_DELETE,
    ID_PL_REFRESH,
    ID_LIB_COPY,
    ID_LIB_ADD_LEFT,
    ID_LIB_ADD_RIGHT
};

} // namespace

ActiveDragState& GetActiveDragState() {
    static ActiveDragState state;
    return state;
}

LibraryBrowserPanel::LibraryBrowserPanel(wxWindow* parent, Callbacks callbacks)
    : wxPanel(parent, wxID_ANY)
    , m_callbacks(std::move(callbacks)) {
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    m_notebook = new wxNotebook(this, wxID_ANY);

    // Tab 1: Playlists
    m_playlistsList = new wxListCtrl(
        m_notebook, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_NONE);
    m_playlistsList->AppendColumn(wxS("Playlist"), wxLIST_FORMAT_LEFT, 180);
    m_playlistsList->AppendColumn(wxS("Tracks"), wxLIST_FORMAT_RIGHT, 56);

    // Tab 2: Library
    m_libraryTree = new wxTreeCtrl(
        m_notebook, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxTR_HAS_BUTTONS | wxTR_LINES_AT_ROOT | wxTR_HIDE_ROOT | wxTR_MULTIPLE | wxBORDER_NONE);

    m_notebook->AddPage(m_playlistsList, wxS("Playlists"), true);
    m_notebook->AddPage(m_libraryTree, wxS("Library"), false);

    sizer->Add(m_notebook, 1, wxEXPAND);
    SetSizer(sizer);
    SetMinSize(wxSize(180, 180));

    // Events - Playlists tab
    m_playlistsList->Bind(wxEVT_SIZE, &LibraryBrowserPanel::OnPlaylistsSize, this);
    m_playlistsList->Bind(wxEVT_LIST_BEGIN_DRAG, &LibraryBrowserPanel::OnPlaylistBeginDrag, this);
    m_playlistsList->Bind(wxEVT_LIST_ITEM_ACTIVATED, &LibraryBrowserPanel::OnPlaylistActivated, this);
    m_playlistsList->Bind(wxEVT_CONTEXT_MENU, &LibraryBrowserPanel::OnPlaylistContextMenu, this);

    // Events - Library tab
    m_libraryTree->Bind(wxEVT_TREE_SEL_CHANGED, &LibraryBrowserPanel::OnTreeSelChanged, this);
    m_libraryTree->Bind(wxEVT_TREE_BEGIN_DRAG, &LibraryBrowserPanel::OnTreeBeginDrag, this);
    m_libraryTree->Bind(wxEVT_CONTEXT_MENU, &LibraryBrowserPanel::OnTreeContextMenu, this);
    m_libraryTree->Bind(wxEVT_SET_FOCUS, &LibraryBrowserPanel::OnTreeSetFocus, this);

    m_notebook->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, &LibraryBrowserPanel::OnNotebookPageChanged, this);
}

void LibraryBrowserPanel::SetLibrary(const MusicLibrary* library) {
    m_library = library;
    PopulatePlaylists();
    PopulateLibraryTree();
}

void LibraryBrowserPanel::RefreshPlaylistsView() {
    PopulatePlaylists();
}

void LibraryBrowserPanel::PopulatePlaylists() {
    m_playlistsList->Freeze();
    m_playlistsList->DeleteAllItems();

    if (m_library) {
        const auto& playlists = m_library->Playlists();
        for (size_t i = 0; i < playlists.size(); ++i) {
            long row = m_playlistsList->InsertItem(
                static_cast<long>(i), wxString::FromUTF8(playlists[i].displayName));
            m_playlistsList->SetItem(row, 1, wxString::Format(wxS("%zu"), playlists[i].trackCount));
            m_playlistsList->SetItemData(row, static_cast<wxUIntPtr>(i));
        }
    }

    m_playlistsList->Thaw();
    ResizePlaylistColumns();
}

void LibraryBrowserPanel::PopulateLibraryTree() {
    m_populatingTree = true;
    m_libraryTree->Freeze();
    m_libraryTree->DeleteAllItems();

    auto* rootData = new LibraryTreeData();
    rootData->kind = TreeNodeKind::Root;
    wxTreeItemId rootId = m_libraryTree->AddRoot(wxS("Library"), -1, -1, rootData);

    if (m_library) {
        const auto& artists = m_library->Artists();
        const auto& tracks = m_library->Tracks();

        for (size_t ai = 0; ai < artists.size(); ++ai) {
            const auto& artist = artists[ai];
            auto* artistData = new LibraryTreeData();
            artistData->kind = TreeNodeKind::Artist;
            artistData->artistIndex = ai;

            wxTreeItemId artistId = m_libraryTree->AppendItem(
                rootId, wxString::FromUTF8(artist.name), -1, -1, artistData);

            for (size_t albi = 0; albi < artist.albums.size(); ++albi) {
                const auto& album = artist.albums[albi];
                auto* albumData = new LibraryTreeData();
                albumData->kind = TreeNodeKind::Album;
                albumData->artistIndex = ai;
                albumData->albumIndex = albi;

                wxTreeItemId albumId = m_libraryTree->AppendItem(
                    artistId, wxString::FromUTF8(album.FormatLabel()), -1, -1, albumData);

                for (size_t trackIdx : album.trackIndices) {
                    const auto& track = tracks[trackIdx];
                    auto* trackData = new LibraryTreeData();
                    trackData->kind = TreeNodeKind::Track;
                    trackData->artistIndex = ai;
                    trackData->albumIndex = albi;
                    trackData->trackIndex = trackIdx;

                    m_libraryTree->AppendItem(
                        albumId, wxString::FromUTF8(track.FormatTrackLabel()), -1, -1, trackData);
                }
            }
        }
    }

    m_libraryTree->Thaw();
    m_populatingTree = false;
}

void LibraryBrowserPanel::ResizePlaylistColumns() {
    const int totalW = m_playlistsList->GetClientSize().GetWidth();
    if (totalW <= 80) {
        return;
    }
    const int countColW = 56;
    const int nameColW = std::max(80, totalW - countColW - 4);
    m_playlistsList->SetColumnWidth(0, nameColW);
    m_playlistsList->SetColumnWidth(1, countColW);
}

void LibraryBrowserPanel::OnPlaylistsSize(wxSizeEvent& event) {
    ResizePlaylistColumns();
    event.Skip();
}

void LibraryBrowserPanel::OnPlaylistBeginDrag(wxListEvent& event) {
    if (!m_library) return;
    long idx = event.GetIndex();
    if (idx < 0 || static_cast<size_t>(idx) >= m_library->Playlists().size()) {
        return;
    }

    const fs::path& plPath = m_library->Playlists()[static_cast<size_t>(idx)].filePath;
    PlaylistDataObject dataObj(plPath);

    auto& dragState = GetActiveDragState();
    dragState.kind = ActiveDragKind::Playlist;
    dragState.sourceId = "playlists";

    wxDropSource dragSource(dataObj, m_playlistsList);
    dragSource.DoDragDrop(wxDrag_CopyOnly);

    dragState.kind = ActiveDragKind::None;
    dragState.sourceId.clear();
}

void LibraryBrowserPanel::OnPlaylistActivated(wxListEvent& event) {
    if (!m_library || !m_callbacks.onLoadPlaylist) return;
    long idx = event.GetIndex();
    if (idx < 0 || static_cast<size_t>(idx) >= m_library->Playlists().size()) {
        return;
    }
    m_callbacks.onLoadPlaylist(m_library->Playlists()[static_cast<size_t>(idx)].filePath, -1);
}

void LibraryBrowserPanel::OnPlaylistContextMenu(wxContextMenuEvent& /*event*/) {
    long sel = m_playlistsList->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    bool hasSelection = (m_library != nullptr && sel >= 0 &&
                         static_cast<size_t>(sel) < m_library->Playlists().size());

    wxMenu menu;
    if (hasSelection) {
        menu.Append(ID_PL_OPEN_LEFT, wxS("Load in Left Pane"));
        menu.Append(ID_PL_OPEN_RIGHT, wxS("Load in Right Pane"));
        menu.AppendSeparator();
#ifdef _WIN32
        menu.Append(ID_PL_IMPORT_FOOBAR2000, wxS("Import to foobar2000"));
        menu.AppendSeparator();
#endif
        menu.Append(ID_PL_RENAME, wxS("Rename Playlist..."));
        menu.Append(ID_PL_DELETE, wxS("Delete Playlist"));
        menu.AppendSeparator();
    }
    menu.Append(ID_PL_NEW, wxS("New Playlist..."));
    menu.Append(ID_PL_REFRESH, wxS("Refresh Library"));

    int chosen = GetPopupMenuSelectionFromUser(menu);
    if (chosen == wxID_NONE) return;

    if (chosen == ID_PL_OPEN_LEFT && hasSelection && m_callbacks.onLoadPlaylist) {
        m_callbacks.onLoadPlaylist(m_library->Playlists()[static_cast<size_t>(sel)].filePath, 0);
    } else if (chosen == ID_PL_OPEN_RIGHT && hasSelection && m_callbacks.onLoadPlaylist) {
        m_callbacks.onLoadPlaylist(m_library->Playlists()[static_cast<size_t>(sel)].filePath, 1);
#ifdef _WIN32
    } else if (chosen == ID_PL_IMPORT_FOOBAR2000 && hasSelection && m_callbacks.onImportToFoobar2000) {
        m_callbacks.onImportToFoobar2000(m_library->Playlists()[static_cast<size_t>(sel)].filePath);
#endif
    } else if (chosen == ID_PL_NEW && m_callbacks.onRequestNewPlaylist) {
        m_callbacks.onRequestNewPlaylist();
    } else if (chosen == ID_PL_RENAME && hasSelection) {
        RenameSelectedPlaylist();
    } else if (chosen == ID_PL_DELETE && hasSelection) {
        DeleteSelectedPlaylist();
    } else if (chosen == ID_PL_REFRESH && m_callbacks.onRequestRefresh) {
        m_callbacks.onRequestRefresh();
    }
}

void LibraryBrowserPanel::RenameSelectedPlaylist() {
    if (!m_library) return;
    long sel = m_playlistsList->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (sel < 0 || static_cast<size_t>(sel) >= m_library->Playlists().size()) return;

    const fs::path oldPath = m_library->Playlists()[static_cast<size_t>(sel)].filePath;
    wxString currentStem = wxString::FromUTF8(PathToUtf8(oldPath.stem()));

    wxTextEntryDialog dlg(this, wxS("Enter new playlist name:"), wxS("Rename Playlist"), currentStem);
    if (dlg.ShowModal() != wxID_OK) return;

    std::string newName = std::string(dlg.GetValue().Trim(true).Trim(false).ToUTF8());
    if (newName.empty()) return;
    if (ToLowerAscii(newName).size() < 5 ||
        ToLowerAscii(newName).substr(newName.size() - 5) != ".m3u8") {
        newName += ".m3u8";
    }

    fs::path newPath = oldPath.parent_path() / Utf8ToPath(newName);
    if (MakePathLookupKey(oldPath) == MakePathLookupKey(newPath)) return;

    std::error_code ec;
    if (fs::exists(newPath, ec)) {
        wxMessageBox(wxS("A playlist with that name already exists."), wxS("Rename Playlist"),
                     wxOK | wxICON_WARNING, this);
        return;
    }

    fs::rename(oldPath, newPath, ec);
    if (ec) {
        wxMessageBox(wxString::FromUTF8("Failed to rename playlist: " + ec.message()),
                     wxS("Rename Playlist"), wxOK | wxICON_ERROR, this);
        return;
    }

    if (m_callbacks.onPlaylistRenamed) {
        m_callbacks.onPlaylistRenamed(oldPath, newPath);
    }
}

void LibraryBrowserPanel::DeleteSelectedPlaylist() {
    if (!m_library) return;
    long sel = m_playlistsList->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (sel < 0 || static_cast<size_t>(sel) >= m_library->Playlists().size()) return;

    const auto& pl = m_library->Playlists()[static_cast<size_t>(sel)];
    int ans = wxMessageBox(
        wxString::Format(wxS("Delete playlist \"%s\" from disk?"),
                         wxString::FromUTF8(pl.displayName)),
        wxS("Delete Playlist"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this);
    if (ans != wxYES) return;

    std::error_code ec;
    fs::remove(pl.filePath, ec);
    if (ec) {
        wxMessageBox(wxString::FromUTF8("Failed to delete playlist: " + ec.message()),
                     wxS("Delete Playlist"), wxOK | wxICON_ERROR, this);
        return;
    }

    if (m_callbacks.onPlaylistDeleted) {
        m_callbacks.onPlaylistDeleted(pl.filePath);
    }
}

std::vector<TrackInfo> LibraryBrowserPanel::CollectTracksForTreeItems(const wxArrayTreeItemIds& items) const {
    std::vector<TrackInfo> result;
    if (!m_library || items.IsEmpty()) {
        return result;
    }

    const auto& artists = m_library->Artists();
    const auto& tracks = m_library->Tracks();
    std::unordered_set<size_t> seen;

    auto addTrack = [&](size_t idx) {
        if (idx < tracks.size() && seen.insert(idx).second) {
            result.push_back(tracks[idx]);
        }
    };

    for (size_t i = 0; i < items.GetCount(); ++i) {
        auto* data = dynamic_cast<LibraryTreeData*>(m_libraryTree->GetItemData(items[i]));
        if (!data) continue;

        if (data->kind == TreeNodeKind::Track) {
            addTrack(data->trackIndex);
        } else if (data->kind == TreeNodeKind::Album) {
            if (data->artistIndex < artists.size() &&
                data->albumIndex < artists[data->artistIndex].albums.size()) {
                for (size_t tIdx : artists[data->artistIndex].albums[data->albumIndex].trackIndices) {
                    addTrack(tIdx);
                }
            }
        } else if (data->kind == TreeNodeKind::Artist) {
            if (data->artistIndex < artists.size()) {
                for (const auto& alb : artists[data->artistIndex].albums) {
                    for (size_t tIdx : alb.trackIndices) {
                        addTrack(tIdx);
                    }
                }
            }
        }
    }
    return result;
}

std::vector<TrackInfo> LibraryBrowserPanel::GetSelectedLibraryTracks() const {
    wxArrayTreeItemIds selections;
    m_libraryTree->GetSelections(selections);
    return CollectTracksForTreeItems(selections);
}

bool LibraryBrowserPanel::HasLibraryFocus() const {
    wxWindow* focused = wxWindow::FindFocus();
    return focused == m_libraryTree;
}

bool LibraryBrowserPanel::CopySelectedLibraryTracks() const {
    auto tracks = GetSelectedLibraryTracks();
    if (tracks.empty()) return false;
    return CopyTracksToClipboard(tracks);
}

void LibraryBrowserPanel::OnTreeSelChanged(wxTreeEvent& event) {
    event.Skip();
    if (m_populatingTree) return;
    if (m_callbacks.onTracksSelected) {
        m_callbacks.onTracksSelected(GetSelectedLibraryTracks());
    }
}

void LibraryBrowserPanel::OnTreeSetFocus(wxFocusEvent& event) {
    event.Skip();
    if (m_populatingTree) return;
    if (m_callbacks.onTracksSelected) {
        auto tracks = GetSelectedLibraryTracks();
        if (!tracks.empty()) {
            m_callbacks.onTracksSelected(tracks);
        }
    }
}

void LibraryBrowserPanel::OnNotebookPageChanged(wxBookCtrlEvent& event) {
    event.Skip();
    if (event.GetSelection() == 1 && m_callbacks.onTracksSelected) {
        auto tracks = GetSelectedLibraryTracks();
        if (!tracks.empty()) {
            m_callbacks.onTracksSelected(tracks);
        }
    }
}

void LibraryBrowserPanel::OnTreeBeginDrag(wxTreeEvent& event) {
    if (!m_library) return;

    wxTreeItemId draggedItem = event.GetItem();
    if (!draggedItem.IsOk()) return;

    wxArrayTreeItemIds selections;
    m_libraryTree->GetSelections(selections);

    bool draggedInSelection = false;
    for (size_t i = 0; i < selections.GetCount(); ++i) {
        if (selections[i] == draggedItem) {
            draggedInSelection = true;
            break;
        }
    }
    if (!draggedInSelection) {
        m_libraryTree->UnselectAll();
        m_libraryTree->SelectItem(draggedItem, true);
        selections.Clear();
        selections.Add(draggedItem);
    }

    auto tracks = CollectTracksForTreeItems(selections);
    if (tracks.empty()) return;

    TrackTransferPayload payload;
    payload.sourceId = "library";
    payload.trackPaths.reserve(tracks.size());
    for (const auto& t : tracks) {
        payload.trackPaths.push_back(t.filePath);
    }

    TracksDataObject dataObj(payload);

    auto& dragState = GetActiveDragState();
    dragState.kind = ActiveDragKind::Tracks;
    dragState.sourceId = "library";

    wxDropSource dragSource(dataObj, m_libraryTree);
    dragSource.DoDragDrop(wxDrag_CopyOnly);

    dragState.kind = ActiveDragKind::None;
    dragState.sourceId.clear();
}

void LibraryBrowserPanel::OnTreeContextMenu(wxContextMenuEvent& /*event*/) {
    auto tracks = GetSelectedLibraryTracks();
    if (tracks.empty()) return;

    wxMenu menu;
    menu.Append(ID_LIB_COPY, wxS("Copy\tCtrl+C"));
    menu.AppendSeparator();
    menu.Append(ID_LIB_ADD_LEFT, wxS("Add to Left Playlist Pane"));
    menu.Append(ID_LIB_ADD_RIGHT, wxS("Add to Right Playlist Pane"));

    int chosen = GetPopupMenuSelectionFromUser(menu);
    if (chosen == ID_LIB_COPY) {
        CopyTracksToClipboard(tracks);
    } else if (chosen == ID_LIB_ADD_LEFT && m_callbacks.onAddTracksToPane) {
        m_callbacks.onAddTracksToPane(tracks, 0);
    } else if (chosen == ID_LIB_ADD_RIGHT && m_callbacks.onAddTracksToPane) {
        m_callbacks.onAddTracksToPane(tracks, 1);
    }
}

} // namespace musync
