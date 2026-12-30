#include "MainFrame.h"

#include <wx/app.h>
#include <wx/config.h>
#include <wx/image.h>

class MusyncApp : public wxApp {
public:
    bool OnInit() override {
        SetAppName(wxS("musync"));
        SetVendorName(wxS("musync"));
        wxInitAllImageHandlers();

        auto* frame = new musync::MainFrame();
        frame->Show(true);
        return true;
    }

    int OnExit() override {
        delete wxConfigBase::Set(nullptr);
        return wxApp::OnExit();
    }
};

wxIMPLEMENT_APP(MusyncApp);
