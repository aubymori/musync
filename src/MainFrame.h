#pragma once

#include "LibraryBrowserPanel.h"
#include "MusicLibrary.h"
#include "PlaylistPane.h"
#include "TrackInfoPanel.h"
#include "TrackMetadata.h"

#include <wx/frame.h>
#include <wx/splitter.h>

#include <atomic>
#include <filesystem>
#include <memory>
#include <thread>

namespace musync {

class MainFrame : public wxFrame {
public:
    MainFrame();
    ~MainFrame() override;

private:
    void BuildMenuBar();
    void BuildLayout();

    void LoadConfigAndStartScan();
    void StartLibraryScan(const std::filesystem::path& folder);
    void StopLibraryScan();
    void UpdateStatusBarSummary();

    PlaylistPane* GetTargetPlaylistPane(int preferredPane = -1);
    PlaylistPane* GetFocusedPlaylistPane() const;
    PlaylistPane* GetPaneById(const std::string& paneId) const;

    // Menu command handlers
    void OnNewPlaylist(wxCommandEvent& event);
    void OnSavePlaylist(wxCommandEvent& event);
    void OnSavePlaylistAs(wxCommandEvent& event);
    void OnSaveAllPlaylists(wxCommandEvent& event);
    void OnChangeLibraryFolder(wxCommandEvent& event);
    void OnResetLibraryFolder(wxCommandEvent& event);
    void OnRefreshLibrary(wxCommandEvent& event);
    void OnSyncFtpDevices(wxCommandEvent& event);
    void OnExit(wxCommandEvent& event);

    void OnEditUndo(wxCommandEvent& event);
    void OnEditRedo(wxCommandEvent& event);
    void OnEditCut(wxCommandEvent& event);
    void OnEditCopy(wxCommandEvent& event);
    void OnEditPaste(wxCommandEvent& event);
    void OnEditDelete(wxCommandEvent& event);
    void OnEditSelectAll(wxCommandEvent& event);

    void OnUpdateEditUI(wxUpdateUIEvent& event);
    void OnUpdateFileUI(wxUpdateUIEvent& event);

    void OnScanProgress(wxThreadEvent& event);
    void OnScanDone(wxThreadEvent& event);
    void OnClose(wxCloseEvent& event);

    std::filesystem::path m_libraryFolder;
    std::shared_ptr<MusicLibrary> m_library;
    CoverArtCache m_coverCache{64};

    wxSplitterWindow* m_mainSplitter = nullptr;
    wxSplitterWindow* m_leftSplitter = nullptr;
    wxSplitterWindow* m_rightSplitter = nullptr;

    TrackInfoPanel* m_trackInfoPanel = nullptr;
    LibraryBrowserPanel* m_browserPanel = nullptr;
    PlaylistPane* m_leftPlaylistPane = nullptr;
    PlaylistPane* m_rightPlaylistPane = nullptr;
    PlaylistPane* m_activePlaylistPane = nullptr;

    std::thread m_scanThread;
    std::atomic<bool> m_cancelScan{false};
    uint64_t m_scanToken = 0;
};

} // namespace musync
