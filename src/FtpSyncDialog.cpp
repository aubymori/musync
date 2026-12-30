#include "FtpSyncDialog.h"
#include "PlatformPaths.h"

#include <wx/checkbox.h>
#include <wx/config.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/statbox.h>

#include <algorithm>

namespace musync {

namespace fs = std::filesystem;

namespace {

struct SyncProgressEventPayload {
    size_t deviceIndex = 0;
    FtpSyncProgress progress;
};

struct DeviceDoneEventPayload {
    size_t deviceIndex = 0;
    FtpSyncResult result;
};

struct AllDoneEventPayload {
    bool cancelled = false;
    size_t succeeded = 0;
    size_t failed = 0;
};

wxDEFINE_EVENT(EVT_FTP_SYNC_PROGRESS, wxThreadEvent);
wxDEFINE_EVENT(EVT_FTP_DEVICE_DONE, wxThreadEvent);
wxDEFINE_EVENT(EVT_FTP_ALL_DONE, wxThreadEvent);

// Sub-dialog for adding or editing a single FTP device
class FtpDeviceEditDialog : public wxDialog {
public:
    FtpDeviceEditDialog(wxWindow* parent, const wxString& title, const FtpDeviceConfig& initial)
        : wxDialog(parent, wxID_ANY, title, wxDefaultPosition, wxDefaultSize,
                   wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
        , m_config(initial) {
        auto* rootSizer = new wxBoxSizer(wxVERTICAL);
        auto* grid = new wxFlexGridSizer(2, 8, 10);
        grid->AddGrowableCol(1, 1);

        grid->Add(new wxStaticText(this, wxID_ANY, wxS("Device Name:")), 0, wxALIGN_CENTER_VERTICAL);
        m_nameCtrl = new wxTextCtrl(this, wxID_ANY, wxString::FromUTF8(initial.name));
        m_nameCtrl->SetHint(wxS("e.g. Android Phone"));
        grid->Add(m_nameCtrl, 1, wxEXPAND);

        grid->Add(new wxStaticText(this, wxID_ANY, wxS("IP Address / Host:")), 0, wxALIGN_CENTER_VERTICAL);
        m_hostCtrl = new wxTextCtrl(this, wxID_ANY, wxString::FromUTF8(initial.host));
        m_hostCtrl->SetHint(wxS("e.g. 192.168.1.42 or 127.0.0.1"));
        grid->Add(m_hostCtrl, 1, wxEXPAND);

        grid->Add(new wxStaticText(this, wxID_ANY, wxS("Port:")), 0, wxALIGN_CENTER_VERTICAL);
        m_portCtrl = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                    wxSP_ARROW_KEYS, 1, 65535, initial.port ? initial.port : 2121);
        grid->Add(m_portCtrl, 0, wxEXPAND);

        grid->Add(new wxStaticText(this, wxID_ANY, wxS("Device Path:")), 0, wxALIGN_CENTER_VERTICAL);
        m_pathCtrl = new wxTextCtrl(this, wxID_ANY, wxString::FromUTF8(initial.remotePath));
        m_pathCtrl->SetHint(wxS("e.g. /Music or /storage/emulated/0/Music"));
        grid->Add(m_pathCtrl, 1, wxEXPAND);

        grid->Add(new wxStaticText(this, wxID_ANY, wxS("Username:")), 0, wxALIGN_CENTER_VERTICAL);
        m_userCtrl = new wxTextCtrl(this, wxID_ANY, wxString::FromUTF8(initial.username));
        m_userCtrl->SetHint(wxS("Leave blank for anonymous"));
        grid->Add(m_userCtrl, 1, wxEXPAND);

        grid->Add(new wxStaticText(this, wxID_ANY, wxS("Password:")), 0, wxALIGN_CENTER_VERTICAL);
        m_passCtrl = new wxTextCtrl(this, wxID_ANY, wxString::FromUTF8(initial.password),
                                    wxDefaultPosition, wxDefaultSize, wxTE_PASSWORD);
        grid->Add(m_passCtrl, 1, wxEXPAND);

        rootSizer->Add(grid, 0, wxEXPAND | wxALL, 12);

        m_deleteExtraChk = new wxCheckBox(
            this, wxID_ANY, wxS("Delete tracks/playlists on device that are no longer in host library"));
        m_deleteExtraChk->SetValue(initial.deleteExtraneous);
        rootSizer->Add(m_deleteExtraChk, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);

        auto* btnSizer = CreateSeparatedButtonSizer(wxOK | wxCANCEL);
        if (btnSizer) {
            rootSizer->Add(btnSizer, 0, wxEXPAND | wxALL, 10);
        }

        SetSizerAndFit(rootSizer);
        SetMinSize(wxSize(420, GetBestSize().GetHeight()));
        CentreOnParent();

        Bind(wxEVT_BUTTON, &FtpDeviceEditDialog::OnOk, this, wxID_OK);
    }

    const FtpDeviceConfig& GetConfig() const { return m_config; }

private:
    void OnOk(wxCommandEvent& /*event*/) {
        std::string host = std::string(m_hostCtrl->GetValue().Trim(true).Trim(false).ToUTF8());
        if (host.empty()) {
            wxMessageBox(wxS("Please enter an IP address or hostname."), wxS("Invalid Device"),
                         wxOK | wxICON_WARNING, this);
            m_hostCtrl->SetFocus();
            return;
        }

        std::string remotePath = std::string(m_pathCtrl->GetValue().Trim(true).Trim(false).ToUTF8());
        if (remotePath.empty()) {
            remotePath = "/";
        }

        m_config.name = std::string(m_nameCtrl->GetValue().Trim(true).Trim(false).ToUTF8());
        m_config.host = std::move(host);
        m_config.port = static_cast<uint16_t>(m_portCtrl->GetValue());
        m_config.remotePath = NormalizeRemotePath(remotePath);
        m_config.username = std::string(m_userCtrl->GetValue().Trim(true).Trim(false).ToUTF8());
        m_config.password = std::string(m_passCtrl->GetValue().ToUTF8());
        m_config.deleteExtraneous = m_deleteExtraChk->GetValue();

        EndModal(wxID_OK);
    }

    FtpDeviceConfig m_config;
    wxTextCtrl* m_nameCtrl = nullptr;
    wxTextCtrl* m_hostCtrl = nullptr;
    wxSpinCtrl* m_portCtrl = nullptr;
    wxTextCtrl* m_pathCtrl = nullptr;
    wxTextCtrl* m_userCtrl = nullptr;
    wxTextCtrl* m_passCtrl = nullptr;
    wxCheckBox* m_deleteExtraChk = nullptr;
};

} // namespace

// ---------------- Config Persistence ----------------

std::vector<FtpDeviceConfig> LoadFtpDevicesFromConfig() {
    std::vector<FtpDeviceConfig> devices;
    wxConfigBase* cfg = wxConfigBase::Get();
    if (!cfg) return devices;

    long count = 0;
    cfg->Read(wxS("/FtpDevices/Count"), &count, 0);
    count = std::clamp<long>(count, 0, 256);

    for (long i = 0; i < count; ++i) {
        wxString prefix = wxString::Format(wxS("/FtpDevices/%ld/"), i);
        wxString name, host, remotePath, user, pass;
        long port = 2121;
        bool delExtra = false;
        bool enabled = true;

        cfg->Read(prefix + wxS("Name"), &name, wxEmptyString);
        cfg->Read(prefix + wxS("Host"), &host, wxEmptyString);
        cfg->Read(prefix + wxS("Port"), &port, 2121);
        cfg->Read(prefix + wxS("RemotePath"), &remotePath, wxS("/Music"));
        cfg->Read(prefix + wxS("Username"), &user, wxEmptyString);
        cfg->Read(prefix + wxS("Password"), &pass, wxEmptyString);
        cfg->Read(prefix + wxS("DeleteExtraneous"), &delExtra, false);
        cfg->Read(prefix + wxS("Enabled"), &enabled, true);

        if (host.empty()) continue;

        FtpDeviceConfig d;
        d.name = std::string(name.ToUTF8());
        d.host = std::string(host.ToUTF8());
        d.port = static_cast<uint16_t>(std::clamp<long>(port, 1, 65535));
        d.remotePath = NormalizeRemotePath(std::string(remotePath.ToUTF8()));
        d.username = std::string(user.ToUTF8());
        d.password = std::string(pass.ToUTF8());
        d.deleteExtraneous = delExtra;
        d.enabled = enabled;
        devices.push_back(std::move(d));
    }
    return devices;
}

void SaveFtpDevicesToConfig(const std::vector<FtpDeviceConfig>& devices) {
    wxConfigBase* cfg = wxConfigBase::Get();
    if (!cfg) return;

    cfg->DeleteGroup(wxS("/FtpDevices"));
    cfg->Write(wxS("/FtpDevices/Count"), static_cast<long>(devices.size()));

    for (size_t i = 0; i < devices.size(); ++i) {
        const auto& d = devices[i];
        wxString prefix = wxString::Format(wxS("/FtpDevices/%zu/"), i);
        cfg->Write(prefix + wxS("Name"), wxString::FromUTF8(d.name));
        cfg->Write(prefix + wxS("Host"), wxString::FromUTF8(d.host));
        cfg->Write(prefix + wxS("Port"), static_cast<long>(d.port));
        cfg->Write(prefix + wxS("RemotePath"), wxString::FromUTF8(d.remotePath));
        cfg->Write(prefix + wxS("Username"), wxString::FromUTF8(d.username));
        cfg->Write(prefix + wxS("Password"), wxString::FromUTF8(d.password));
        cfg->Write(prefix + wxS("DeleteExtraneous"), d.deleteExtraneous);
        cfg->Write(prefix + wxS("Enabled"), d.enabled);
    }
    cfg->Flush();
}

// ---------------- FtpSyncDialog ----------------

FtpSyncDialog::FtpSyncDialog(wxWindow* parent, const fs::path& libraryFolder)
    : wxDialog(parent, wxID_ANY, wxS("FTP Device Sync"), wxDefaultPosition, wxSize(760, 540),
               wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
    , m_libraryFolder(libraryFolder) {
    SetMinSize(wxSize(640, 440));
    m_devices = LoadFtpDevicesFromConfig();
    m_deviceStatuses.assign(m_devices.size(), "Ready");

    BuildUi();
    RefreshDeviceList();
    UpdateControlStates();
    CentreOnParent();

    Bind(EVT_FTP_SYNC_PROGRESS, &FtpSyncDialog::OnSyncProgressEvent, this);
    Bind(EVT_FTP_DEVICE_DONE, &FtpSyncDialog::OnDeviceDoneEvent, this);
    Bind(EVT_FTP_ALL_DONE, &FtpSyncDialog::OnAllDoneEvent, this);
    Bind(wxEVT_CLOSE_WINDOW, &FtpSyncDialog::OnCloseWindow, this);
}

FtpSyncDialog::~FtpSyncDialog() {
    StopWorkerThread();
}

void FtpSyncDialog::BuildUi() {
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* libLabel = new wxStaticText(
        this, wxID_ANY,
        wxString::Format(wxS("Host library: %s"), wxString::FromUTF8(PathToUtf8(m_libraryFolder))));
    root->Add(libLabel, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);

    // Devices section
    auto* devBox = new wxStaticBoxSizer(wxHORIZONTAL, this, wxS("Target FTP Devices"));

    m_deviceList = new wxListCtrl(
        this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxLC_REPORT | wxLC_SINGLE_SEL);
    m_deviceList->EnableCheckBoxes(true);
    m_deviceList->AppendColumn(wxS("Device"), wxLIST_FORMAT_LEFT, 130);
    m_deviceList->AppendColumn(wxS("IP / Host"), wxLIST_FORMAT_LEFT, 130);
    m_deviceList->AppendColumn(wxS("Port"), wxLIST_FORMAT_RIGHT, 56);
    m_deviceList->AppendColumn(wxS("Device Path"), wxLIST_FORMAT_LEFT, 160);
    m_deviceList->AppendColumn(wxS("Status"), wxLIST_FORMAT_LEFT, 140);

    auto* devBtnCol = new wxBoxSizer(wxVERTICAL);
    m_addBtn = new wxButton(this, wxID_ANY, wxS("Add..."));
    m_editBtn = new wxButton(this, wxID_ANY, wxS("Edit..."));
    m_removeBtn = new wxButton(this, wxID_ANY, wxS("Remove"));
    m_testBtn = new wxButton(this, wxID_ANY, wxS("Test"));

    devBtnCol->Add(m_addBtn, 0, wxEXPAND | wxBOTTOM, 6);
    devBtnCol->Add(m_editBtn, 0, wxEXPAND | wxBOTTOM, 6);
    devBtnCol->Add(m_removeBtn, 0, wxEXPAND | wxBOTTOM, 12);
    devBtnCol->Add(m_testBtn, 0, wxEXPAND);

    devBox->Add(m_deviceList, 1, wxEXPAND | wxALL, 6);
    devBox->Add(devBtnCol, 0, wxTOP | wxRIGHT | wxBOTTOM, 6);
    root->Add(devBox, 1, wxEXPAND | wxALL, 10);

    // Progress & log section
    auto* logBox = new wxStaticBoxSizer(wxVERTICAL, this, wxS("Sync Progress"));
    m_progressLabel = new wxStaticText(this, wxID_ANY, wxS("Idle"));
    m_progressGauge = new wxGauge(this, wxID_ANY, 100);
    m_logText = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(-1, 130),
                               wxTE_MULTILINE | wxTE_READONLY | wxHSCROLL);

    logBox->Add(m_progressLabel, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 6);
    logBox->Add(m_progressGauge, 0, wxEXPAND | wxALL, 6);
    logBox->Add(m_logText, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    root->Add(logBox, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);

    // Bottom buttons
    auto* bottomRow = new wxBoxSizer(wxHORIZONTAL);
    m_syncCheckedBtn = new wxButton(this, wxID_ANY, wxS("Sync Checked Devices"));
    m_syncSelectedBtn = new wxButton(this, wxID_ANY, wxS("Sync Selected"));
    m_cancelBtn = new wxButton(this, wxID_ANY, wxS("Cancel Sync"));
    m_closeBtn = new wxButton(this, wxID_CLOSE, wxS("Close"));

    bottomRow->Add(m_syncCheckedBtn, 0, wxRIGHT, 8);
    bottomRow->Add(m_syncSelectedBtn, 0, wxRIGHT, 8);
    bottomRow->Add(m_cancelBtn, 0, wxRIGHT, 8);
    bottomRow->AddStretchSpacer(1);
    bottomRow->Add(m_closeBtn, 0);

    root->Add(bottomRow, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    SetSizer(root);

    m_addBtn->Bind(wxEVT_BUTTON, &FtpSyncDialog::OnAddDevice, this);
    m_editBtn->Bind(wxEVT_BUTTON, &FtpSyncDialog::OnEditDevice, this);
    m_removeBtn->Bind(wxEVT_BUTTON, &FtpSyncDialog::OnRemoveDevice, this);
    m_testBtn->Bind(wxEVT_BUTTON, &FtpSyncDialog::OnTestDevice, this);
    m_syncCheckedBtn->Bind(wxEVT_BUTTON, &FtpSyncDialog::OnSyncChecked, this);
    m_syncSelectedBtn->Bind(wxEVT_BUTTON, &FtpSyncDialog::OnSyncSelected, this);
    m_cancelBtn->Bind(wxEVT_BUTTON, &FtpSyncDialog::OnCancelSync, this);
    m_closeBtn->Bind(wxEVT_BUTTON, &FtpSyncDialog::OnCloseButton, this);

    m_deviceList->Bind(wxEVT_LIST_ITEM_ACTIVATED, &FtpSyncDialog::OnDeviceActivated, this);
    m_deviceList->Bind(wxEVT_LIST_ITEM_SELECTED, &FtpSyncDialog::OnDeviceSelected, this);
    m_deviceList->Bind(wxEVT_LIST_ITEM_DESELECTED, &FtpSyncDialog::OnDeviceSelected, this);
    m_deviceList->Bind(wxEVT_LIST_ITEM_CHECKED, &FtpSyncDialog::OnDeviceChecked, this);
    m_deviceList->Bind(wxEVT_LIST_ITEM_UNCHECKED, &FtpSyncDialog::OnDeviceChecked, this);
}

void FtpSyncDialog::RefreshDeviceList(long selectIndex) {
    m_populatingList = true;
    m_deviceList->Freeze();
    m_deviceList->DeleteAllItems();

    if (m_deviceStatuses.size() != m_devices.size()) {
        m_deviceStatuses.assign(m_devices.size(), "Ready");
    }

    for (size_t i = 0; i < m_devices.size(); ++i) {
        const auto& d = m_devices[i];
        long row = m_deviceList->InsertItem(static_cast<long>(i), wxString::FromUTF8(d.DisplayName()));
        m_deviceList->SetItem(row, 1, wxString::FromUTF8(d.host));
        m_deviceList->SetItem(row, 2, wxString::Format(wxS("%u"), static_cast<unsigned>(d.port)));
        m_deviceList->SetItem(row, 3, wxString::FromUTF8(d.remotePath));
        m_deviceList->SetItem(row, 4, wxString::FromUTF8(m_deviceStatuses[i]));
        m_deviceList->CheckItem(row, d.enabled);
    }

    if (selectIndex >= 0 && static_cast<size_t>(selectIndex) < m_devices.size()) {
        m_deviceList->SetItemState(selectIndex, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                                   wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
    }

    m_deviceList->Thaw();
    m_populatingList = false;
    UpdateControlStates();
}

void FtpSyncDialog::UpdateControlStates() {
    long sel = m_deviceList->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    bool hasSel = (sel >= 0 && static_cast<size_t>(sel) < m_devices.size());

    bool anyChecked = false;
    for (const auto& d : m_devices) {
        if (d.enabled) {
            anyChecked = true;
            break;
        }
    }

    m_addBtn->Enable(!m_syncRunning);
    m_editBtn->Enable(!m_syncRunning && hasSel);
    m_removeBtn->Enable(!m_syncRunning && hasSel);
    m_testBtn->Enable(!m_syncRunning && hasSel);
    m_syncCheckedBtn->Enable(!m_syncRunning && anyChecked);
    m_syncSelectedBtn->Enable(!m_syncRunning && hasSel);
    m_cancelBtn->Enable(m_syncRunning);
    m_closeBtn->Enable(!m_syncRunning);
}

void FtpSyncDialog::AppendLog(const wxString& line) {
    m_logText->AppendText(line + wxS("\n"));
}

void FtpSyncDialog::OnAddDevice(wxCommandEvent& /*event*/) {
    FtpDeviceConfig initial;
    initial.port = 2121;
    initial.remotePath = "/Music";
    initial.enabled = true;

    FtpDeviceEditDialog dlg(this, wxS("Add FTP Device"), initial);
    if (dlg.ShowModal() != wxID_OK) return;

    m_devices.push_back(dlg.GetConfig());
    m_deviceStatuses.push_back("Ready");
    SaveFtpDevicesToConfig(m_devices);
    RefreshDeviceList(static_cast<long>(m_devices.size() - 1));
}

void FtpSyncDialog::OnEditDevice(wxCommandEvent& /*event*/) {
    long sel = m_deviceList->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (sel < 0 || static_cast<size_t>(sel) >= m_devices.size()) return;

    FtpDeviceEditDialog dlg(this, wxS("Edit FTP Device"), m_devices[static_cast<size_t>(sel)]);
    if (dlg.ShowModal() != wxID_OK) return;

    m_devices[static_cast<size_t>(sel)] = dlg.GetConfig();
    m_deviceStatuses[static_cast<size_t>(sel)] = "Ready";
    SaveFtpDevicesToConfig(m_devices);
    RefreshDeviceList(sel);
}

void FtpSyncDialog::OnRemoveDevice(wxCommandEvent& /*event*/) {
    long sel = m_deviceList->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (sel < 0 || static_cast<size_t>(sel) >= m_devices.size()) return;

    const auto& d = m_devices[static_cast<size_t>(sel)];
    int ans = wxMessageBox(
        wxString::Format(wxS("Remove FTP device \"%s\" (%s:%u)?"),
                         wxString::FromUTF8(d.DisplayName()),
                         wxString::FromUTF8(d.host),
                         static_cast<unsigned>(d.port)),
        wxS("Remove Device"), wxYES_NO | wxICON_QUESTION, this);
    if (ans != wxYES) return;

    m_devices.erase(m_devices.begin() + sel);
    m_deviceStatuses.erase(m_deviceStatuses.begin() + sel);
    SaveFtpDevicesToConfig(m_devices);
    RefreshDeviceList(std::min<long>(sel, static_cast<long>(m_devices.size()) - 1));
}

void FtpSyncDialog::OnTestDevice(wxCommandEvent& /*event*/) {
    long sel = m_deviceList->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (sel < 0 || static_cast<size_t>(sel) >= m_devices.size()) return;

    const auto& d = m_devices[static_cast<size_t>(sel)];
    wxBusyCursor wait;
    std::string msg;
    bool ok = TestFtpDeviceConnection(d, &msg);
    m_deviceStatuses[static_cast<size_t>(sel)] = ok ? "Connected OK" : "Connection failed";
    m_deviceList->SetItem(sel, 4, wxString::FromUTF8(m_deviceStatuses[static_cast<size_t>(sel)]));
    AppendLog(wxString::Format(wxS("[Test %s] %s"),
                               wxString::FromUTF8(d.DisplayName()),
                               wxString::FromUTF8(msg)));
    wxMessageBox(wxString::FromUTF8(msg), wxS("Connection Test"),
                 wxOK | (ok ? wxICON_INFORMATION : wxICON_ERROR), this);
}

void FtpSyncDialog::OnDeviceActivated(wxListEvent& /*event*/) {
    if (!m_syncRunning) {
        wxCommandEvent dummy;
        OnEditDevice(dummy);
    }
}

void FtpSyncDialog::OnDeviceSelected(wxListEvent& event) {
    event.Skip();
    UpdateControlStates();
}

void FtpSyncDialog::OnDeviceChecked(wxListEvent& event) {
    event.Skip();
    if (m_populatingList) return;
    long idx = event.GetIndex();
    if (idx >= 0 && static_cast<size_t>(idx) < m_devices.size()) {
        m_devices[static_cast<size_t>(idx)].enabled = m_deviceList->IsItemChecked(idx);
        SaveFtpDevicesToConfig(m_devices);
        UpdateControlStates();
    }
}

void FtpSyncDialog::OnSyncChecked(wxCommandEvent& /*event*/) {
    std::vector<size_t> indices;
    for (size_t i = 0; i < m_devices.size(); ++i) {
        if (m_devices[i].enabled) indices.push_back(i);
    }
    if (!indices.empty()) {
        StartSync(indices);
    }
}

void FtpSyncDialog::OnSyncSelected(wxCommandEvent& /*event*/) {
    long sel = m_deviceList->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (sel >= 0 && static_cast<size_t>(sel) < m_devices.size()) {
        StartSync({static_cast<size_t>(sel)});
    }
}

void FtpSyncDialog::StartSync(const std::vector<size_t>& deviceIndices) {
    StopWorkerThread();

    m_syncRunning = true;
    m_cancelFlag.store(false, std::memory_order_relaxed);
    m_progressGauge->SetRange(100);
    m_progressGauge->SetValue(0);
    m_progressLabel->SetLabel(wxS("Starting FTP sync..."));
    AppendLog(wxString::Format(wxS("--- Starting sync to %zu device(s) ---"), deviceIndices.size()));

    for (size_t idx : deviceIndices) {
        if (idx < m_deviceStatuses.size()) {
            m_deviceStatuses[idx] = "Queued";
            m_deviceList->SetItem(static_cast<long>(idx), 4, wxS("Queued"));
        }
    }
    UpdateControlStates();

    // Snapshot device configs and library root for worker thread
    std::vector<std::pair<size_t, FtpDeviceConfig>> jobs;
    jobs.reserve(deviceIndices.size());
    for (size_t idx : deviceIndices) {
        if (idx < m_devices.size()) {
            jobs.emplace_back(idx, m_devices[idx]);
        }
    }
    fs::path libraryRoot = m_libraryFolder;

    m_workerThread = std::thread([this, jobs = std::move(jobs), libraryRoot]() {
        size_t succeeded = 0;
        size_t failed = 0;

        for (const auto& [devIdx, devCfg] : jobs) {
            if (m_cancelFlag.load(std::memory_order_relaxed)) {
                break;
            }

            FtpSyncResult res = SyncLibraryToFtpDevice(
                libraryRoot,
                devCfg,
                [this, devIdx](const FtpSyncProgress& prog) {
                    auto* evt = new wxThreadEvent(EVT_FTP_SYNC_PROGRESS);
                    evt->SetPayload(SyncProgressEventPayload{devIdx, prog});
                    wxQueueEvent(this, evt);
                },
                &m_cancelFlag);

            if (res.success) ++succeeded;
            else if (!res.cancelled) ++failed;

            auto* doneEvt = new wxThreadEvent(EVT_FTP_DEVICE_DONE);
            doneEvt->SetPayload(DeviceDoneEventPayload{devIdx, std::move(res)});
            wxQueueEvent(this, doneEvt);
        }

        auto* allEvt = new wxThreadEvent(EVT_FTP_ALL_DONE);
        allEvt->SetPayload(AllDoneEventPayload{
            m_cancelFlag.load(std::memory_order_relaxed), succeeded, failed});
        wxQueueEvent(this, allEvt);
    });
}

void FtpSyncDialog::StopWorkerThread() {
    m_cancelFlag.store(true, std::memory_order_relaxed);
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
    m_cancelFlag.store(false, std::memory_order_relaxed);
}

void FtpSyncDialog::OnCancelSync(wxCommandEvent& /*event*/) {
    if (m_syncRunning) {
        m_cancelFlag.store(true, std::memory_order_relaxed);
        m_cancelBtn->Enable(false);
        m_progressLabel->SetLabel(wxS("Cancelling..."));
        AppendLog(wxS("Cancellation requested..."));
    }
}

void FtpSyncDialog::OnSyncProgressEvent(wxThreadEvent& event) {
    auto p = event.GetPayload<SyncProgressEventPayload>();
    const auto& prog = p.progress;

    if (p.deviceIndex < m_deviceStatuses.size()) {
        m_deviceStatuses[p.deviceIndex] = prog.stage;
        m_deviceList->SetItem(static_cast<long>(p.deviceIndex), 4, wxString::FromUTF8(prog.stage));
    }

    wxString label = wxString::Format(wxS("[%s] %s"),
                                      wxString::FromUTF8(prog.deviceName),
                                      wxString::FromUTF8(prog.stage));
    if (!prog.currentItem.empty() && prog.stage != "Done") {
        label += wxS(": ") + wxString::FromUTF8(prog.currentItem);
    }
    m_progressLabel->SetLabel(label);

    if (prog.totalItems > 0) {
        int pct = static_cast<int>((prog.completedItems * 100) / prog.totalItems);
        m_progressGauge->SetValue(std::clamp(pct, 0, 100));
    } else {
        m_progressGauge->Pulse();
    }

    if (prog.stage == "Uploaded track" || prog.stage == "Uploaded playlist" ||
        prog.stage == "Deleting removed file") {
        AppendLog(wxString::Format(wxS("[%s] %s: %s"),
                                   wxString::FromUTF8(prog.deviceName),
                                   wxString::FromUTF8(prog.stage),
                                   wxString::FromUTF8(prog.currentItem)));
    }
}

void FtpSyncDialog::OnDeviceDoneEvent(wxThreadEvent& event) {
    auto p = event.GetPayload<DeviceDoneEventPayload>();
    const auto& res = p.result;

    std::string statusText;
    if (res.success) {
        statusText = "OK (" + std::to_string(res.tracksUploaded) + " tracks, " +
                     std::to_string(res.playlistsUploaded) + " playlists)";
    } else if (res.cancelled) {
        statusText = "Cancelled";
    } else {
        statusText = "Failed";
    }

    if (p.deviceIndex < m_deviceStatuses.size()) {
        m_deviceStatuses[p.deviceIndex] = statusText;
        m_deviceList->SetItem(static_cast<long>(p.deviceIndex), 4, wxString::FromUTF8(statusText));
    }

    AppendLog(wxString::Format(wxS("[%s] %s"),
                               wxString::FromUTF8(res.deviceName),
                               wxString::FromUTF8(res.message)));
}

void FtpSyncDialog::OnAllDoneEvent(wxThreadEvent& event) {
    auto p = event.GetPayload<AllDoneEventPayload>();
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
    m_syncRunning = false;
    m_progressGauge->SetValue(p.cancelled ? 0 : 100);

    wxString summary;
    if (p.cancelled) {
        summary = wxS("Sync cancelled.");
    } else {
        summary = wxString::Format(wxS("Finished: %zu succeeded, %zu failed."), p.succeeded, p.failed);
    }
    m_progressLabel->SetLabel(summary);
    AppendLog(wxS("--- ") + summary + wxS(" ---"));
    UpdateControlStates();
}

void FtpSyncDialog::OnCloseButton(wxCommandEvent& /*event*/) {
    Close();
}

void FtpSyncDialog::OnCloseWindow(wxCloseEvent& event) {
    if (m_syncRunning) {
        if (event.CanVeto()) {
            int ans = wxMessageBox(wxS("A sync is currently in progress. Cancel and close?"),
                                   wxS("Sync In Progress"), wxYES_NO | wxICON_QUESTION, this);
            if (ans != wxYES) {
                event.Veto();
                return;
            }
        }
        StopWorkerThread();
        m_syncRunning = false;
    }
    EndModal(wxID_CLOSE);
}

} // namespace musync
