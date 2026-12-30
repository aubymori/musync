#pragma once

#include "TrackMetadata.h"

#include <wx/bitmap.h>
#include <wx/image.h>
#include <wx/panel.h>
#include <wx/stattext.h>

#include <cstdint>
#include <vector>

namespace musync {

// Custom panel that paints a centered, aspect-ratio-preserved album cover or clean placeholder.
class CoverArtView : public wxPanel {
public:
    explicit CoverArtView(wxWindow* parent);

    void SetCoverImage(const wxImage& image, uint64_t imageHash);
    void ClearCover(const wxString& placeholderText);

private:
    void OnPaint(wxPaintEvent& event);
    void OnSize(wxSizeEvent& event);
    void RebuildScaledBitmap(const wxSize& targetSize);

    wxImage m_sourceImage;
    uint64_t m_imageHash = 0;
    wxBitmap m_scaledBitmap;
    wxSize m_cachedSize;
    wxString m_placeholderText;
};

// Top-left pane: displays shared album cover of selected track(s) and metadata below.
class TrackInfoPanel : public wxPanel {
public:
    TrackInfoPanel(wxWindow* parent, CoverArtCache* coverCache);

    void SetSelectedTracks(const std::vector<TrackInfo>& tracks);
    void Clear();

private:
    CoverArtCache* m_coverCache = nullptr;
    CoverArtView* m_coverView = nullptr;
    wxStaticText* m_titleLabel = nullptr;
    wxStaticText* m_artistLabel = nullptr;
    wxStaticText* m_albumLabel = nullptr;
    wxStaticText* m_detailsLabel = nullptr;
    uint64_t m_lastCoverHash = 0;
};

} // namespace musync
