#include "MainFrame.h"
#include "DragDropData.h"
#include "FtpSyncDialog.h"
#include "PlatformPaths.h"
#ifdef _WIN32
#include "Foobar2000Import.h"
#endif

#include <wx/config.h>
#include <wx/dirdlg.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>

namespace musync {

namespace fs = std::filesystem;

namespace {

enum {
    ID_FILE_NEW_PLAYLIST = wxID_HIGHEST + 1,
    ID_FILE_SAVE_PLAYLIST,
    ID_FILE_SAVE_PLAYLIST_AS,
    ID_FILE_SAVE_ALL,
    ID_FILE_CHANGE_LIBRARY,
    ID_FILE_RESET_LIBRARY,
    ID_FILE_REFRESH_LIBRARY,
    ID_SYNC_FTP_DEVICES
};

struct ScanProgressPayload {
    uint64_t token = 0;
    size_t tracks = 0;
    size_t playlists = 0;
};

struct ScanDonePayload {
    uint64_t token = 0;
    std::shared_ptr<MusicLibrary> library;
};

wxDEFINE_EVENT(EVT_LIBRARY_SCAN_PROGRESS, wxThreadEvent);
wxDEFINE_EVENT(EVT_LIBRARY_SCAN_DONE, wxThreadEvent);

} // namespace

MainFrame::MainFrame()
    : wxFrame(nullptr, wxID_ANY, wxS("musync - Playlist Manager"), wxDefaultPosition, wxSize(1280, 800)) {
    SetMinSize(wxSize(820, 520));
    CreateStatusBar();

    BuildMenuBar();
    BuildLayout();

    Bind(EVT_LIBRARY_SCAN_PROGRESS, &MainFrame::OnScanProgress, this);
    Bind(EVT_LIBRARY_SCAN_DONE, &MainFrame::OnScanDone, this);
    Bind(wxEVT_CLOSE_WINDOW, &MainFrame::OnClose, this);

    Centre();
    LoadConfigAndStartScan();
}

MainFrame::~MainFrame() {
    StopLibraryScan();
}

void MainFrame::BuildMenuBar() {
    auto* menuBar = new wxMenuBar();

    // File menu
    auto* fileMenu = new wxMenu();
    fileMenu->Append(ID_FILE_NEW_PLAYLIST, wxS("&New Playlist\tCtrl+N"));
    fileMenu->Append(ID_FILE_SAVE_PLAYLIST, wxS("&Save Playlist\tCtrl+S"));
    fileMenu->Append(ID_FILE_SAVE_PLAYLIST_AS, wxS("Save Playlist &As...\tCtrl+Shift+S"));
    fileMenu->Append(ID_FILE_SAVE_ALL, wxS("Save A&ll Playlists"));
    fileMenu->AppendSeparator();
    fileMenu->Append(ID_FILE_CHANGE_LIBRARY, wxS("Change Music &Library Folder..."));
    fileMenu->Append(ID_FILE_RESET_LIBRARY, wxS("Reset to Default Music Folder"));
    fileMenu->Append(ID_FILE_REFRESH_LIBRARY, wxS("&Refresh Library\tF5"));
    fileMenu->AppendSeparator();
    fileMenu->Append(wxID_EXIT, wxS("E&xit"));
    menuBar->Append(fileMenu, wxS("&File"));

    // Edit menu
    auto* editMenu = new wxMenu();
    editMenu->Append(wxID_UNDO, wxS("&Undo\tCtrl+Z"));
    editMenu->Append(wxID_REDO, wxS("&Redo\tCtrl+Y"));
    editMenu->AppendSeparator();
    editMenu->Append(wxID_CUT, wxS("Cu&t\tCtrl+X"));
    editMenu->Append(wxID_COPY, wxS("&Copy\tCtrl+C"));
    editMenu->Append(wxID_PASTE, wxS("&Paste\tCtrl+V"));
    editMenu->Append(wxID_DELETE, wxS("&Delete\tDel"));
    editMenu->AppendSeparator();
    editMenu->Append(wxID_SELECTALL, wxS("Select &All\tCtrl+A"));
    menuBar->Append(editMenu, wxS("&Edit"));

    // Sync menu
    auto* syncMenu = new wxMenu();
    syncMenu->Append(ID_SYNC_FTP_DEVICES, wxS("&FTP Devices...\tCtrl+Shift+Y"));
    menuBar->Append(syncMenu, wxS("&Sync"));

    SetMenuBar(menuBar);

    Bind(wxEVT_MENU, &MainFrame::OnNewPlaylist, this, ID_FILE_NEW_PLAYLIST);
    Bind(wxEVT_MENU, &MainFrame::OnSavePlaylist, this, ID_FILE_SAVE_PLAYLIST);
    Bind(wxEVT_MENU, &MainFrame::OnSavePlaylistAs, this, ID_FILE_SAVE_PLAYLIST_AS);
    Bind(wxEVT_MENU, &MainFrame::OnSaveAllPlaylists, this, ID_FILE_SAVE_ALL);
    Bind(wxEVT_MENU, &MainFrame::OnChangeLibraryFolder, this, ID_FILE_CHANGE_LIBRARY);
    Bind(wxEVT_MENU, &MainFrame::OnResetLibraryFolder, this, ID_FILE_RESET_LIBRARY);
    Bind(wxEVT_MENU, &MainFrame::OnRefreshLibrary, this, ID_FILE_REFRESH_LIBRARY);
    Bind(wxEVT_MENU, &MainFrame::OnSyncFtpDevices, this, ID_SYNC_FTP_DEVICES);
    Bind(wxEVT_MENU, &MainFrame::OnExit, this, wxID_EXIT);

    Bind(wxEVT_MENU, &MainFrame::OnEditUndo, this, wxID_UNDO);
    Bind(wxEVT_MENU, &MainFrame::OnEditRedo, this, wxID_REDO);
    Bind(wxEVT_MENU, &MainFrame::OnEditCut, this, wxID_CUT);
    Bind(wxEVT_MENU, &MainFrame::OnEditCopy, this, wxID_COPY);
    Bind(wxEVT_MENU, &MainFrame::OnEditPaste, this, wxID_PASTE);
    Bind(wxEVT_MENU, &MainFrame::OnEditDelete, this, wxID_DELETE);
    Bind(wxEVT_MENU, &MainFrame::OnEditSelectAll, this, wxID_SELECTALL);

    Bind(wxEVT_UPDATE_UI, &MainFrame::OnUpdateFileUI, this, ID_FILE_SAVE_PLAYLIST);
    Bind(wxEVT_UPDATE_UI, &MainFrame::OnUpdateFileUI, this, ID_FILE_SAVE_PLAYLIST_AS);
    Bind(wxEVT_UPDATE_UI, &MainFrame::OnUpdateFileUI, this, ID_FILE_SAVE_ALL);

    Bind(wxEVT_UPDATE_UI, &MainFrame::OnUpdateEditUI, this, wxID_UNDO);
    Bind(wxEVT_UPDATE_UI, &MainFrame::OnUpdateEditUI, this, wxID_REDO);
    Bind(wxEVT_UPDATE_UI, &MainFrame::OnUpdateEditUI, this, wxID_CUT);
    Bind(wxEVT_UPDATE_UI, &MainFrame::OnUpdateEditUI, this, wxID_COPY);
    Bind(wxEVT_UPDATE_UI, &MainFrame::OnUpdateEditUI, this, wxID_PASTE);
    Bind(wxEVT_UPDATE_UI, &MainFrame::OnUpdateEditUI, this, wxID_DELETE);
    Bind(wxEVT_UPDATE_UI, &MainFrame::OnUpdateEditUI, this, wxID_SELECTALL);
}

void MainFrame::BuildLayout() {
    const long splitterStyle = wxSP_LIVE_UPDATE | wxSP_3DSASH;

    // Main horizontal split (left column | right area)
    m_mainSplitter = new wxSplitterWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, splitterStyle);
    m_mainSplitter->SetMinimumPaneSize(220);

    // Left side split vertically into top (album cover + track info) and bottom (tab control)
    m_leftSplitter = new wxSplitterWindow(m_mainSplitter, wxID_ANY, wxDefaultPosition, wxDefaultSize, splitterStyle);
    m_leftSplitter->SetMinimumPaneSize(180);

    m_trackInfoPanel = new TrackInfoPanel(m_leftSplitter, &m_coverCache);

    LibraryBrowserPanel::Callbacks browserCb;
    browserCb.onTracksSelected = [this](const std::vector<TrackInfo>& tracks) {
        m_trackInfoPanel->SetSelectedTracks(tracks);
    };
    browserCb.onLoadPlaylist = [this](const fs::path& path, int targetPane) {
        if (PlaylistPane* pane = GetTargetPlaylistPane(targetPane)) {
            pane->LoadPlaylist(path);
            m_activePlaylistPane = pane;
        }
    };
    browserCb.onAddTracksToPane = [this](const std::vector<TrackInfo>& tracks, int targetPane) {
        if (PlaylistPane* pane = GetTargetPlaylistPane(targetPane)) {
            pane->AppendTracks(tracks);
            m_activePlaylistPane = pane;
        }
    };
    browserCb.onRequestNewPlaylist = [this]() {
        wxCommandEvent dummy;
        OnNewPlaylist(dummy);
    };
    browserCb.onRequestRefresh = [this]() {
        StartLibraryScan(m_libraryFolder);
    };
    browserCb.onPlaylistDeleted = [this](const fs::path& deletedPath) {
        m_leftPlaylistPane->NotifyPlaylistDeleted(deletedPath);
        m_rightPlaylistPane->NotifyPlaylistDeleted(deletedPath);
        if (m_library) {
            m_library->RefreshPlaylists();
            m_browserPanel->RefreshPlaylistsView();
            UpdateStatusBarSummary();
        }
    };
    browserCb.onPlaylistRenamed = [this](const fs::path& oldPath, const fs::path& newPath) {
        m_leftPlaylistPane->NotifyPlaylistRenamed(oldPath, newPath);
        m_rightPlaylistPane->NotifyPlaylistRenamed(oldPath, newPath);
        if (m_library) {
            m_library->RefreshPlaylists();
            m_browserPanel->RefreshPlaylistsView();
        }
    };
#ifdef _WIN32
    browserCb.onImportToFoobar2000 = [this](const fs::path& plPath) {
        if (IsFoobar2000Running()) {
            wxMessageBox(
                wxS("Cannot import while foobar2000 is running. Please close foobar2000 and try again."),
                wxS("Import to foobar2000"),
                wxOK | wxICON_WARNING,
                this);
            return;
        }

        // If this playlist is currently open with unsaved edits in either pane, offer to save first
        const std::string targetKey = MakePathLookupKey(plPath);
        for (PlaylistPane* pane : {m_leftPlaylistPane, m_rightPlaylistPane}) {
            if (pane && pane->HasPlaylist() && pane->IsDirty() && pane->CurrentPlaylist().HasFile() &&
                MakePathLookupKey(pane->CurrentPlaylist().filePath) == targetKey) {
                int ans = wxMessageBox(
                    wxString::Format(wxS("Playlist \"%s\" has unsaved changes. Save before importing to foobar2000?"),
                                     wxString::FromUTF8(pane->CurrentPlaylist().name)),
                    wxS("Import to foobar2000"),
                    wxYES_NO | wxCANCEL | wxICON_QUESTION,
                    this);
                if (ans == wxCANCEL) {
                    return;
                }
                if (ans == wxYES && !pane->SavePlaylist()) {
                    return;
                }
                break;
            }
        }

        const std::string plName = PathToUtf8(plPath.stem());
        Foobar2000ImportResult res = ImportM3u8ToFoobar2000(plPath, plName);
        if (res.success) {
            SetStatusText(wxString::FromUTF8(res.message));
            wxMessageBox(wxString::FromUTF8(res.message),
                         wxS("Import to foobar2000"),
                         wxOK | wxICON_INFORMATION,
                         this);
        } else {
            wxMessageBox(wxString::FromUTF8(res.message),
                         wxS("Import to foobar2000"),
                         wxOK | wxICON_WARNING,
                         this);
        }
    };
#endif

    m_browserPanel = new LibraryBrowserPanel(m_leftSplitter, std::move(browserCb));
    m_leftSplitter->SplitHorizontally(m_trackInfoPanel, m_browserPanel, 300);
    m_leftSplitter->SetSashGravity(0.35);

    // Right side split horizontally into two identical playlist panes
    m_rightSplitter = new wxSplitterWindow(m_mainSplitter, wxID_ANY, wxDefaultPosition, wxDefaultSize, splitterStyle);
    m_rightSplitter->SetMinimumPaneSize(220);

    auto makePaneCallbacks = [this]() {
        PlaylistPane::Callbacks cb;
        cb.getLibrary = [this]() -> const MusicLibrary* {
            return m_library.get();
        };
        cb.getDefaultSaveDir = [this]() -> fs::path {
            return m_libraryFolder;
        };
        cb.onTracksSelected = [this](const std::vector<TrackInfo>& tracks) {
            m_trackInfoPanel->SetSelectedTracks(tracks);
        };
        cb.onPaneFocused = [this](PlaylistPane* pane) {
            m_activePlaylistPane = pane;
        };
        cb.onPlaylistSaved = [this](const fs::path& /*savedPath*/) {
            if (m_library) {
                m_library->RefreshPlaylists();
                m_browserPanel->RefreshPlaylistsView();
                UpdateStatusBarSummary();
            }
        };
        cb.onRemoveMovedFromPane = [this](const std::string& sourcePaneId, const std::vector<size_t>& indices) {
            if (PlaylistPane* src = GetPaneById(sourcePaneId)) {
                src->RemoveIndices(indices);
            }
        };
        return cb;
    };

    m_leftPlaylistPane = new PlaylistPane(m_rightSplitter, "pane0", makePaneCallbacks());
    m_rightPlaylistPane = new PlaylistPane(m_rightSplitter, "pane1", makePaneCallbacks());
    m_activePlaylistPane = m_leftPlaylistPane;

    m_rightSplitter->SplitVertically(m_leftPlaylistPane, m_rightPlaylistPane, 0);
    m_rightSplitter->SetSashGravity(0.5);

    m_mainSplitter->SplitVertically(m_leftSplitter, m_rightSplitter, 320);
    m_mainSplitter->SetSashGravity(0.0);

    auto* frameSizer = new wxBoxSizer(wxVERTICAL);
    frameSizer->Add(m_mainSplitter, 1, wxEXPAND);
    SetSizer(frameSizer);
}

void MainFrame::LoadConfigAndStartScan() {
    fs::path configuredPath;
    if (wxConfigBase* cfg = wxConfigBase::Get()) {
        wxString saved;
        if (cfg->Read(wxS("/Library/Folder"), &saved) && !saved.empty()) {
            configuredPath = Utf8ToPath(std::string(saved.ToUTF8()));
        }
    }

    std::error_code ec;
    if (configuredPath.empty() || !fs::exists(configuredPath, ec) || !fs::is_directory(configuredPath, ec)) {
        configuredPath = GetDefaultMusicFolder();
    }

    StartLibraryScan(configuredPath);
}

void MainFrame::StopLibraryScan() {
    m_cancelScan.store(true, std::memory_order_relaxed);
    if (m_scanThread.joinable()) {
        m_scanThread.join();
    }
    m_cancelScan.store(false, std::memory_order_relaxed);
}

void MainFrame::StartLibraryScan(const fs::path& folder) {
    StopLibraryScan();

    m_libraryFolder = folder;
    m_coverCache.Clear();
    const uint64_t token = ++m_scanToken;

    SetStatusText(wxString::Format(wxS("Scanning music library: %s ..."),
                                   wxString::FromUTF8(PathToUtf8(folder))));

    m_scanThread = std::thread([this, folder, token]() {
        auto lib = std::make_shared<MusicLibrary>(MusicLibrary::Scan(
            folder,
            [this, token](size_t tracks, size_t playlists) {
                if (m_cancelScan.load(std::memory_order_relaxed)) return;
                auto* evt = new wxThreadEvent(EVT_LIBRARY_SCAN_PROGRESS);
                evt->SetPayload(ScanProgressPayload{token, tracks, playlists});
                wxQueueEvent(this, evt);
            },
            &m_cancelScan));

        if (!m_cancelScan.load(std::memory_order_relaxed)) {
            auto* doneEvt = new wxThreadEvent(EVT_LIBRARY_SCAN_DONE);
            doneEvt->SetPayload(ScanDonePayload{token, std::move(lib)});
            wxQueueEvent(this, doneEvt);
        }
    });
}

void MainFrame::UpdateStatusBarSummary() {
    if (!m_library) {
        SetStatusText(wxString::FromUTF8("Library: " + PathToUtf8(m_libraryFolder)));
        return;
    }

    std::error_code ec;
    if (!fs::exists(m_libraryFolder, ec)) {
        SetStatusText(wxString::Format(
            wxS("Library folder not found: %s (Use File -> Change Music Library Folder...)"),
            wxString::FromUTF8(PathToUtf8(m_libraryFolder))));
        return;
    }

    SetStatusText(wxString::Format(
        wxS("Library: %s  |  %zu tracks  |  %zu playlists"),
        wxString::FromUTF8(PathToUtf8(m_libraryFolder)),
        m_library->Tracks().size(),
        m_library->Playlists().size()));
}

void MainFrame::OnScanProgress(wxThreadEvent& event) {
    auto p = event.GetPayload<ScanProgressPayload>();
    if (p.token != m_scanToken) return;
    SetStatusText(wxString::Format(
        wxS("Scanning %s ... (%zu tracks, %zu playlists)"),
        wxString::FromUTF8(PathToUtf8(m_libraryFolder)),
        p.tracks,
        p.playlists));
}

void MainFrame::OnScanDone(wxThreadEvent& event) {
    auto payload = event.GetPayload<ScanDonePayload>();
    if (payload.token != m_scanToken) return;

    m_library = std::move(payload.library);
    m_browserPanel->SetLibrary(m_library.get());
    m_leftPlaylistPane->RefreshMetadataFromLibrary();
    m_rightPlaylistPane->RefreshMetadataFromLibrary();
    UpdateStatusBarSummary();
}

PlaylistPane* MainFrame::GetPaneById(const std::string& paneId) const {
    if (m_leftPlaylistPane && m_leftPlaylistPane->PaneId() == paneId) return m_leftPlaylistPane;
    if (m_rightPlaylistPane && m_rightPlaylistPane->PaneId() == paneId) return m_rightPlaylistPane;
    return nullptr;
}

PlaylistPane* MainFrame::GetFocusedPlaylistPane() const {
    if (m_leftPlaylistPane && m_leftPlaylistPane->ContainsFocus()) return m_leftPlaylistPane;
    if (m_rightPlaylistPane && m_rightPlaylistPane->ContainsFocus()) return m_rightPlaylistPane;
    return nullptr;
}

PlaylistPane* MainFrame::GetTargetPlaylistPane(int preferredPane) {
    if (preferredPane == 0) return m_leftPlaylistPane;
    if (preferredPane == 1) return m_rightPlaylistPane;

    // Auto-select: prefer an empty pane first, otherwise the active pane
    if (!m_leftPlaylistPane->HasPlaylist()) return m_leftPlaylistPane;
    if (!m_rightPlaylistPane->HasPlaylist()) return m_rightPlaylistPane;
    return m_activePlaylistPane ? m_activePlaylistPane : m_leftPlaylistPane;
}

void MainFrame::OnNewPlaylist(wxCommandEvent& /*event*/) {
    PlaylistPane* target = GetFocusedPlaylistPane();
    if (!target) {
        target = GetTargetPlaylistPane(-1);
    }
    if (target) {
        target->CreateNewPlaylist("Untitled");
        m_activePlaylistPane = target;
    }
}

void MainFrame::OnSavePlaylist(wxCommandEvent& /*event*/) {
    PlaylistPane* pane = GetFocusedPlaylistPane();
    if (!pane) pane = m_activePlaylistPane;
    if (pane && pane->HasPlaylist()) {
        pane->SavePlaylist();
    }
}

void MainFrame::OnSavePlaylistAs(wxCommandEvent& /*event*/) {
    PlaylistPane* pane = GetFocusedPlaylistPane();
    if (!pane) pane = m_activePlaylistPane;
    if (pane && pane->HasPlaylist()) {
        pane->SavePlaylistAs();
    }
}

void MainFrame::OnSaveAllPlaylists(wxCommandEvent& /*event*/) {
    if (m_leftPlaylistPane->HasPlaylist() && m_leftPlaylistPane->IsDirty()) {
        m_leftPlaylistPane->SavePlaylist();
    }
    if (m_rightPlaylistPane->HasPlaylist() && m_rightPlaylistPane->IsDirty()) {
        m_rightPlaylistPane->SavePlaylist();
    }
}

void MainFrame::OnChangeLibraryFolder(wxCommandEvent& /*event*/) {
    wxDirDialog dlg(
        this,
        wxS("Select Music Library Folder"),
        wxString::FromUTF8(PathToUtf8(m_libraryFolder)),
        wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);

    if (dlg.ShowModal() != wxID_OK) {
        return;
    }

    fs::path chosen = Utf8ToPath(std::string(dlg.GetPath().ToUTF8()));
    if (wxConfigBase* cfg = wxConfigBase::Get()) {
        cfg->Write(wxS("/Library/Folder"), wxString::FromUTF8(PathToUtf8(chosen)));
        cfg->Flush();
    }

    StartLibraryScan(chosen);
}

void MainFrame::OnResetLibraryFolder(wxCommandEvent& /*event*/) {
    fs::path defFolder = GetDefaultMusicFolder();
    if (wxConfigBase* cfg = wxConfigBase::Get()) {
        cfg->DeleteEntry(wxS("/Library/Folder"));
        cfg->Flush();
    }
    StartLibraryScan(defFolder);
}

void MainFrame::OnRefreshLibrary(wxCommandEvent& /*event*/) {
    StartLibraryScan(m_libraryFolder);
}

void MainFrame::OnSyncFtpDevices(wxCommandEvent& /*event*/) {
    // Offer to save any dirty playlists before syncing so devices receive the latest versions
    bool anyDirty = (m_leftPlaylistPane->HasPlaylist() && m_leftPlaylistPane->IsDirty()) ||
                    (m_rightPlaylistPane->HasPlaylist() && m_rightPlaylistPane->IsDirty());
    if (anyDirty) {
        int ans = wxMessageBox(
            wxS("You have unsaved playlist changes. Save all open playlists before syncing?"),
            wxS("FTP Device Sync"),
            wxYES_NO | wxCANCEL | wxICON_QUESTION,
            this);
        if (ans == wxCANCEL) {
            return;
        }
        if (ans == wxYES) {
            if (m_leftPlaylistPane->HasPlaylist() && m_leftPlaylistPane->IsDirty() &&
                !m_leftPlaylistPane->SavePlaylist()) {
                return;
            }
            if (m_rightPlaylistPane->HasPlaylist() && m_rightPlaylistPane->IsDirty() &&
                !m_rightPlaylistPane->SavePlaylist()) {
                return;
            }
        }
    }

    FtpSyncDialog dlg(this, m_libraryFolder);
    dlg.ShowModal();
}

void MainFrame::OnExit(wxCommandEvent& /*event*/) {
    Close();
}

void MainFrame::OnEditUndo(wxCommandEvent& /*event*/) {
    if (PlaylistPane* pane = GetFocusedPlaylistPane()) {
        pane->Undo();
    } else if (m_activePlaylistPane) {
        m_activePlaylistPane->Undo();
    }
}

void MainFrame::OnEditRedo(wxCommandEvent& /*event*/) {
    if (PlaylistPane* pane = GetFocusedPlaylistPane()) {
        pane->Redo();
    } else if (m_activePlaylistPane) {
        m_activePlaylistPane->Redo();
    }
}

void MainFrame::OnEditCut(wxCommandEvent& /*event*/) {
    if (PlaylistPane* pane = GetFocusedPlaylistPane()) {
        pane->CutSelected();
    }
}

void MainFrame::OnEditCopy(wxCommandEvent& /*event*/) {
    if (PlaylistPane* pane = GetFocusedPlaylistPane()) {
        pane->CopySelected();
    } else if (m_browserPanel->HasLibraryFocus()) {
        m_browserPanel->CopySelectedLibraryTracks();
    }
}

void MainFrame::OnEditPaste(wxCommandEvent& /*event*/) {
    PlaylistPane* pane = GetFocusedPlaylistPane();
    if (!pane) pane = m_activePlaylistPane;
    if (pane) {
        pane->Paste();
    }
}

void MainFrame::OnEditDelete(wxCommandEvent& /*event*/) {
    if (PlaylistPane* pane = GetFocusedPlaylistPane()) {
        pane->DeleteSelected();
    }
}

void MainFrame::OnEditSelectAll(wxCommandEvent& /*event*/) {
    if (PlaylistPane* pane = GetFocusedPlaylistPane()) {
        pane->SelectAll();
    }
}

void MainFrame::OnUpdateFileUI(wxUpdateUIEvent& event) {
    PlaylistPane* pane = GetFocusedPlaylistPane();
    if (!pane) pane = m_activePlaylistPane;

    switch (event.GetId()) {
    case ID_FILE_SAVE_PLAYLIST:
        event.Enable(pane && pane->HasPlaylist() && (pane->IsDirty() || !pane->CurrentPlaylist().HasFile()));
        break;
    case ID_FILE_SAVE_PLAYLIST_AS:
        event.Enable(pane && pane->HasPlaylist());
        break;
    case ID_FILE_SAVE_ALL:
        event.Enable((m_leftPlaylistPane->HasPlaylist() && m_leftPlaylistPane->IsDirty()) ||
                     (m_rightPlaylistPane->HasPlaylist() && m_rightPlaylistPane->IsDirty()));
        break;
    default:
        break;
    }
}

void MainFrame::OnUpdateEditUI(wxUpdateUIEvent& event) {
    PlaylistPane* focusedPane = GetFocusedPlaylistPane();
    PlaylistPane* activePane = focusedPane ? focusedPane : m_activePlaylistPane;

    switch (event.GetId()) {
    case wxID_UNDO:
        event.Enable(activePane && activePane->CanUndo());
        break;
    case wxID_REDO:
        event.Enable(activePane && activePane->CanRedo());
        break;
    case wxID_CUT:
    case wxID_DELETE:
        event.Enable(focusedPane && !focusedPane->GetSelectedIndices().empty());
        break;
    case wxID_COPY:
        if (focusedPane) {
            event.Enable(!focusedPane->GetSelectedIndices().empty());
        } else if (m_browserPanel->HasLibraryFocus()) {
            event.Enable(!m_browserPanel->GetSelectedLibraryTracks().empty());
        } else {
            event.Enable(false);
        }
        break;
    case wxID_PASTE:
        event.Enable(activePane != nullptr && ClipboardHasTracks());
        break;
    case wxID_SELECTALL:
        event.Enable(focusedPane && focusedPane->HasPlaylist() &&
                     !focusedPane->CurrentPlaylist().tracks.empty());
        break;
    default:
        break;
    }
}

void MainFrame::OnClose(wxCloseEvent& event) {
    if (event.CanVeto()) {
        if (!m_leftPlaylistPane->ConfirmSaveIfDirty() ||
            !m_rightPlaylistPane->ConfirmSaveIfDirty()) {
            event.Veto();
            return;
        }
    }
    StopLibraryScan();
    Destroy();
}

} // namespace musync
