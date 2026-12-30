#pragma once

#include "FtpSync.h"

#include <wx/button.h>
#include <wx/dialog.h>
#include <wx/gauge.h>
#include <wx/listctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <atomic>
#include <filesystem>
#include <thread>
#include <vector>

namespace musync {

// Loads and saves FTP device profiles using wxConfigBase.
std::vector<FtpDeviceConfig> LoadFtpDevicesFromConfig();
void SaveFtpDevicesToConfig(const std::vector<FtpDeviceConfig>& devices);

// Dialog to manage multiple FTP sync devices and sync the host music library & playlists to them.
class FtpSyncDialog : public wxDialog {
public:
    FtpSyncDialog(wxWindow* parent, const std::filesystem::path& libraryFolder);
    ~FtpSyncDialog() override;

private:
    void BuildUi();
    void RefreshDeviceList(long selectIndex = -1);
    void UpdateControlStates();
    void AppendLog(const wxString& line);

    void StartSync(const std::vector<size_t>& deviceIndices);
    void StopWorkerThread();

    void OnAddDevice(wxCommandEvent& event);
    void OnEditDevice(wxCommandEvent& event);
    void OnRemoveDevice(wxCommandEvent& event);
    void OnTestDevice(wxCommandEvent& event);
    void OnSyncChecked(wxCommandEvent& event);
    void OnSyncSelected(wxCommandEvent& event);
    void OnCancelSync(wxCommandEvent& event);
    void OnCloseButton(wxCommandEvent& event);
    void OnCloseWindow(wxCloseEvent& event);

    void OnDeviceActivated(wxListEvent& event);
    void OnDeviceSelected(wxListEvent& event);
    void OnDeviceChecked(wxListEvent& event);

    void OnSyncProgressEvent(wxThreadEvent& event);
    void OnDeviceDoneEvent(wxThreadEvent& event);
    void OnAllDoneEvent(wxThreadEvent& event);

    std::filesystem::path m_libraryFolder;
    std::vector<FtpDeviceConfig> m_devices;
    std::vector<std::string> m_deviceStatuses;

    wxListCtrl* m_deviceList = nullptr;
    wxButton* m_addBtn = nullptr;
    wxButton* m_editBtn = nullptr;
    wxButton* m_removeBtn = nullptr;
    wxButton* m_testBtn = nullptr;
    wxButton* m_syncCheckedBtn = nullptr;
    wxButton* m_syncSelectedBtn = nullptr;
    wxButton* m_cancelBtn = nullptr;
    wxButton* m_closeBtn = nullptr;
    wxStaticText* m_progressLabel = nullptr;
    wxGauge* m_progressGauge = nullptr;
    wxTextCtrl* m_logText = nullptr;

    bool m_syncRunning = false;
    bool m_populatingList = false;
    std::atomic<bool> m_cancelFlag{false};
    std::thread m_workerThread;
};

} // namespace musync
