#include "TrackInfoPanel.h"
#include "PlatformPaths.h"

#include <wx/dcbuffer.h>
#include <wx/log.h>
#include <wx/mstream.h>
#include <wx/settings.h>
#include <wx/sizer.h>

#include <algorithm>
#include <unordered_set>

namespace musync {

// ---------------- CoverArtView ----------------

CoverArtView::CoverArtView(wxWindow* parent)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE)
    , m_placeholderText(wxS("No Selection")) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetMinSize(wxSize(120, 120));

    Bind(wxEVT_PAINT, &CoverArtView::OnPaint, this);
    Bind(wxEVT_SIZE, &CoverArtView::OnSize, this);
}

void CoverArtView::SetCoverImage(const wxImage& image, uint64_t imageHash) {
    if (m_imageHash == imageHash && m_sourceImage.IsOk()) {
        return;
    }
    m_sourceImage = image;
    m_imageHash = imageHash;
    m_scaledBitmap = wxNullBitmap;
    m_cachedSize = wxSize(0, 0);
    m_placeholderText.clear();
    Refresh(false);
}

void CoverArtView::ClearCover(const wxString& placeholderText) {
    if (!m_sourceImage.IsOk() && m_placeholderText == placeholderText) {
        return;
    }
    m_sourceImage = wxNullImage;
    m_imageHash = 0;
    m_scaledBitmap = wxNullBitmap;
    m_cachedSize = wxSize(0, 0);
    m_placeholderText = placeholderText;
    Refresh(false);
}

void CoverArtView::OnSize(wxSizeEvent& event) {
    m_scaledBitmap = wxNullBitmap;
    m_cachedSize = wxSize(0, 0);
    Refresh(false);
    event.Skip();
}

void CoverArtView::RebuildScaledBitmap(const wxSize& targetSize) {
    if (!m_sourceImage.IsOk() || targetSize.x <= 4 || targetSize.y <= 4) {
        m_scaledBitmap = wxNullBitmap;
        return;
    }

    const int margin = 8;
    const int availW = std::max(16, targetSize.x - margin * 2);
    const int availH = std::max(16, targetSize.y - margin * 2);

    const double srcW = static_cast<double>(m_sourceImage.GetWidth());
    const double srcH = static_cast<double>(m_sourceImage.GetHeight());
    if (srcW <= 0.0 || srcH <= 0.0) {
        m_scaledBitmap = wxNullBitmap;
        return;
    }

    const double scale = std::min(availW / srcW, availH / srcH);
    const int dstW = std::max(1, static_cast<int>(srcW * scale + 0.5));
    const int dstH = std::max(1, static_cast<int>(srcH * scale + 0.5));

    wxImage scaled = m_sourceImage.Scale(dstW, dstH, wxIMAGE_QUALITY_HIGH);
    m_scaledBitmap = wxBitmap(scaled);
    m_cachedSize = targetSize;
}

void CoverArtView::OnPaint(wxPaintEvent& /*event*/) {
    wxAutoBufferedPaintDC dc(this);
    const wxSize sz = GetClientSize();

    wxColour bgCol = wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE);
    dc.SetBackground(wxBrush(bgCol));
    dc.Clear();

    if (sz.x < 16 || sz.y < 16) {
        return;
    }

    if (m_sourceImage.IsOk()) {
        if (!m_scaledBitmap.IsOk() || m_cachedSize != sz) {
            RebuildScaledBitmap(sz);
        }
        if (m_scaledBitmap.IsOk()) {
            const int bw = m_scaledBitmap.GetWidth();
            const int bh = m_scaledBitmap.GetHeight();
            const int x = (sz.x - bw) / 2;
            const int y = (sz.y - bh) / 2;

            dc.DrawBitmap(m_scaledBitmap, x, y, false);

            wxColour borderCol = wxSystemSettings::GetColour(wxSYS_COLOUR_BTNSHADOW);
            dc.SetPen(wxPen(borderCol, 1));
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawRectangle(x, y, bw, bh);
            return;
        }
    }

    // Placeholder square frame
    const int margin = 10;
    const int side = std::max(24, std::min(sz.x - margin * 2, sz.y - margin * 2));
    const int x = (sz.x - side) / 2;
    const int y = (sz.y - side) / 2;

    wxColour cardBg = bgCol.ChangeLightness(95);
    wxColour borderCol = wxSystemSettings::GetColour(wxSYS_COLOUR_BTNSHADOW);
    wxColour mutedText = wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT);

    dc.SetPen(wxPen(borderCol, 1));
    dc.SetBrush(wxBrush(cardBg));
    dc.DrawRoundedRectangle(x, y, side, side, 6);

    // Draw a subtle minimalist musical note glyph if there's enough space
    if (side >= 70) {
        const int cx = x + side / 2;
        const int cy = y + side / 2 - 8;
        dc.SetPen(wxPen(mutedText, 2));
        dc.SetBrush(wxBrush(mutedText));
        dc.DrawEllipse(cx - 14, cy + 4, 11, 8);
        dc.DrawEllipse(cx + 4, cy + 1, 11, 8);
        dc.DrawLine(cx - 4, cy + 7, cx - 4, cy - 16);
        dc.DrawLine(cx + 14, cy + 4, cx + 14, cy - 19);
        dc.SetPen(wxPen(mutedText, 3));
        dc.DrawLine(cx - 4, cy - 16, cx + 14, cy - 19);
    }

    if (!m_placeholderText.empty()) {
        wxFont f = GetFont();
        f.MakeSmaller();
        dc.SetFont(f);
        dc.SetTextForeground(mutedText);
        wxSize ts = dc.GetTextExtent(m_placeholderText);
        int tx = x + (side - ts.x) / 2;
        int ty = (side >= 70) ? (y + side - ts.y - 10) : (y + (side - ts.y) / 2);
        dc.DrawText(m_placeholderText, tx, ty);
    }
}

// ---------------- TrackInfoPanel ----------------

TrackInfoPanel::TrackInfoPanel(wxWindow* parent, CoverArtCache* coverCache)
    : wxPanel(parent, wxID_ANY)
    , m_coverCache(coverCache) {
    auto* mainSizer = new wxBoxSizer(wxVERTICAL);

    m_coverView = new CoverArtView(this);
    mainSizer->Add(m_coverView, 1, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 6);

    auto* infoSizer = new wxBoxSizer(wxVERTICAL);
    const long labelStyle = wxALIGN_CENTRE_HORIZONTAL | wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE;

    m_titleLabel = new wxStaticText(this, wxID_ANY, wxS("No track selected"), wxDefaultPosition, wxDefaultSize, labelStyle);
    wxFont boldFont = m_titleLabel->GetFont();
    boldFont.MakeBold();
    m_titleLabel->SetFont(boldFont);

    m_artistLabel = new wxStaticText(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, labelStyle);
    m_albumLabel = new wxStaticText(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, labelStyle);
    m_detailsLabel = new wxStaticText(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, labelStyle);
    m_detailsLabel->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));

    wxFont smallFont = m_detailsLabel->GetFont();
    smallFont.MakeSmaller();
    m_detailsLabel->SetFont(smallFont);

    infoSizer->Add(m_titleLabel, 0, wxEXPAND | wxBOTTOM, 2);
    infoSizer->Add(m_artistLabel, 0, wxEXPAND | wxBOTTOM, 2);
    infoSizer->Add(m_albumLabel, 0, wxEXPAND | wxBOTTOM, 2);
    infoSizer->Add(m_detailsLabel, 0, wxEXPAND);

    mainSizer->Add(infoSizer, 0, wxEXPAND | wxALL, 8);
    SetSizer(mainSizer);
    SetMinSize(wxSize(180, 180));
}

void TrackInfoPanel::Clear() {
    m_lastCoverHash = 0;
    m_coverView->ClearCover(wxS("No Selection"));
    m_titleLabel->SetLabel(wxS("No track selected"));
    m_artistLabel->SetLabel(wxEmptyString);
    m_albumLabel->SetLabel(wxEmptyString);
    m_detailsLabel->SetLabel(wxEmptyString);
    Layout();
}

void TrackInfoPanel::SetSelectedTracks(const std::vector<TrackInfo>& tracks) {
    if (tracks.empty()) {
        Clear();
        return;
    }

    // Determine whether all selected tracks share a single album cover
    std::shared_ptr<const CoverArt> sharedCover;
    bool allShareCover = true;
    bool anyHasCover = false;

    if (m_coverCache) {
        for (size_t i = 0; i < tracks.size(); ++i) {
            auto art = m_coverCache->Get(tracks[i].filePath);
            if (!art || !art->IsValid()) {
                allShareCover = false;
                if (i == 0) {
                    // Check if a later track has cover? Doesn't matter: not all share one.
                    break;
                }
                break;
            }
            anyHasCover = true;
            if (i == 0) {
                sharedCover = art;
            } else if (art->hash != sharedCover->hash) {
                allShareCover = false;
                break;
            }
        }
    } else {
        allShareCover = false;
    }

    if (allShareCover && sharedCover && sharedCover->IsValid()) {
        if (m_lastCoverHash != sharedCover->hash) {
            wxLogNull suppressLog;
            wxMemoryInputStream memStream(sharedCover->data.data(), sharedCover->data.size());
            wxImage img(memStream, wxBITMAP_TYPE_ANY);
            if (img.IsOk()) {
                m_coverView->SetCoverImage(img, sharedCover->hash);
                m_lastCoverHash = sharedCover->hash;
            } else {
                m_lastCoverHash = 0;
                m_coverView->ClearCover(wxS("Invalid Cover"));
            }
        }
    } else {
        m_lastCoverHash = 0;
        if (tracks.size() > 1 && anyHasCover) {
            m_coverView->ClearCover(wxS("Multiple Covers"));
        } else {
            m_coverView->ClearCover(wxS("No Cover Art"));
        }
    }

    // Populate metadata text below album cover
    if (tracks.size() == 1) {
        const TrackInfo& t = tracks[0];
        m_titleLabel->SetLabel(wxString::FromUTF8(t.EffectiveTitle()));
        m_artistLabel->SetLabel(wxString::FromUTF8(t.EffectiveArtist()));

        std::string albumText = t.EffectiveAlbum();
        if (t.year > 0) {
            albumText += " (" + std::to_string(t.year) + ")";
        }
        m_albumLabel->SetLabel(wxString::FromUTF8(albumText));

        std::string details;
        if (t.trackNumber > 0) {
            details += "Track " + std::to_string(t.trackNumber);
        }
        if (t.durationSeconds > 0) {
            if (!details.empty()) details += " \xE2\x80\xA2 ";
            details += t.FormattedDuration();
        }
        if (!t.format.empty()) {
            if (!details.empty()) details += " \xE2\x80\xA2 ";
            details += t.format;
        }
        m_detailsLabel->SetLabel(wxString::FromUTF8(details));
    } else {
        m_titleLabel->SetLabel(wxString::Format(wxS("%zu tracks selected"), tracks.size()));

        std::unordered_set<std::string> artists;
        std::unordered_set<std::string> albums;
        std::string firstArtist;
        std::string firstAlbum;
        int sharedYear = -1;
        int totalDuration = 0;

        for (const auto& t : tracks) {
            std::string a = t.EffectiveArtist();
            std::string ak = ToLowerAscii(a);
            if (artists.insert(ak).second && firstArtist.empty()) {
                firstArtist = a;
            }
            std::string alb = t.EffectiveAlbum();
            std::string albk = ToLowerAscii(alb);
            if (albums.insert(albk).second && firstAlbum.empty()) {
                firstAlbum = alb;
            }
            if (sharedYear == -1) {
                sharedYear = t.year;
            } else if (sharedYear != t.year) {
                sharedYear = 0;
            }
            if (t.durationSeconds > 0) {
                totalDuration += t.durationSeconds;
            }
        }

        if (artists.size() == 1) {
            m_artistLabel->SetLabel(wxString::FromUTF8(firstArtist));
        } else {
            m_artistLabel->SetLabel(wxString::Format(wxS("%zu artists"), artists.size()));
        }

        if (albums.size() == 1) {
            std::string albLabel = firstAlbum;
            if (sharedYear > 0) {
                albLabel += " (" + std::to_string(sharedYear) + ")";
            }
            m_albumLabel->SetLabel(wxString::FromUTF8(albLabel));
        } else {
            m_albumLabel->SetLabel(wxString::Format(wxS("%zu albums"), albums.size()));
        }

        if (totalDuration > 0) {
            m_detailsLabel->SetLabel(wxString::FromUTF8("Total duration: " + FormatDurationSeconds(totalDuration)));
        } else {
            m_detailsLabel->SetLabel(wxEmptyString);
        }
    }

    Layout();
}

} // namespace musync
