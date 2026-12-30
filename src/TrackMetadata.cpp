#include "TrackMetadata.h"
#include "PlatformPaths.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

namespace musync {

namespace fs = std::filesystem;

namespace {

constexpr uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;

uint16_t ReadBE16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t ReadBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

uint64_t ReadBE64(const uint8_t* p) {
    return (static_cast<uint64_t>(ReadBE32(p)) << 32) | ReadBE32(p + 4);
}

uint16_t ReadLE16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t ReadLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t ReadLE64(const uint8_t* p) {
    return static_cast<uint64_t>(ReadLE32(p)) |
           (static_cast<uint64_t>(ReadLE32(p + 4)) << 32);
}

uint32_t ReadSynchsafe32(const uint8_t* p) {
    return ((static_cast<uint32_t>(p[0]) & 0x7Fu) << 21) |
           ((static_cast<uint32_t>(p[1]) & 0x7Fu) << 14) |
           ((static_cast<uint32_t>(p[2]) & 0x7Fu) << 7) |
           (static_cast<uint32_t>(p[3]) & 0x7Fu);
}

std::string TrimWhitespace(std::string s) {
    // Strip embedded nulls too
    while (!s.empty() && (s.back() == '\0' || s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.pop_back();
    }
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        ++start;
    }
    if (start > 0) {
        s.erase(0, start);
    }
    return s;
}

int ParseLeadingInt(const std::string& s) {
    size_t i = 0;
    while (i < s.size() && !std::isdigit(static_cast<unsigned char>(s[i]))) {
        ++i;
    }
    if (i >= s.size()) {
        return 0;
    }
    int val = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
        val = val * 10 + (s[i] - '0');
        if (val > 999999) {
            break;
        }
        ++i;
    }
    return val;
}

int ParseYear(const std::string& s) {
    // Find a 4-digit year like 1900..2199
    for (size_t i = 0; i + 4 <= s.size(); ++i) {
        if (std::isdigit(static_cast<unsigned char>(s[i])) &&
            std::isdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isdigit(static_cast<unsigned char>(s[i + 2])) &&
            std::isdigit(static_cast<unsigned char>(s[i + 3]))) {
            int y = (s[i] - '0') * 1000 + (s[i + 1] - '0') * 100 +
                    (s[i + 2] - '0') * 10 + (s[i + 3] - '0');
            if (y >= 1000 && y <= 2999) {
                return y;
            }
        }
    }
    return 0;
}

void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp == 0) {
        return;
    }
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string DecodeLatin1(const uint8_t* data, size_t len) {
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        if (data[i] == 0) {
            break;
        }
        AppendUtf8(out, data[i]);
    }
    return TrimWhitespace(std::move(out));
}

std::string DecodeUtf16(const uint8_t* data, size_t len, bool defaultBigEndian) {
    if (len < 2) {
        return {};
    }
    bool bigEndian = defaultBigEndian;
    size_t pos = 0;
    if (data[0] == 0xFF && data[1] == 0xFE) {
        bigEndian = false;
        pos = 2;
    } else if (data[0] == 0xFE && data[1] == 0xFF) {
        bigEndian = true;
        pos = 2;
    }

    std::string out;
    out.reserve(len);
    while (pos + 1 < len) {
        uint16_t u1 = bigEndian ? ReadBE16(data + pos) : ReadLE16(data + pos);
        pos += 2;
        if (u1 == 0) {
            break;
        }
        if (u1 >= 0xD800 && u1 <= 0xDBFF && pos + 1 < len) {
            uint16_t u2 = bigEndian ? ReadBE16(data + pos) : ReadLE16(data + pos);
            if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                pos += 2;
                uint32_t cp = 0x10000u + ((static_cast<uint32_t>(u1 - 0xD800) << 10) | (u2 - 0xDC00));
                AppendUtf8(out, cp);
                continue;
            }
        }
        AppendUtf8(out, u1);
    }
    return TrimWhitespace(std::move(out));
}

std::string DecodeId3Text(uint8_t encoding, const uint8_t* data, size_t len) {
    if (len == 0) {
        return {};
    }
    switch (encoding) {
    case 0: // ISO-8859-1
        return DecodeLatin1(data, len);
    case 1: // UTF-16 with BOM
        return DecodeUtf16(data, len, false);
    case 2: // UTF-16BE without BOM
        return DecodeUtf16(data, len, true);
    case 3: // UTF-8
    default: {
        size_t actualLen = 0;
        while (actualLen < len && data[actualLen] != 0) {
            ++actualLen;
        }
        return TrimWhitespace(std::string(reinterpret_cast<const char*>(data), actualLen));
    }
    }
}

std::vector<uint8_t> RemoveUnsync(const uint8_t* data, size_t len) {
    std::vector<uint8_t> out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(data[i]);
        if (data[i] == 0xFF && i + 1 < len && data[i + 1] == 0x00) {
            ++i; // skip inserted 0x00
        }
    }
    return out;
}

std::vector<uint8_t> Base64Decode(const std::string& in) {
    static const std::array<int8_t, 256> kTable = [] {
        std::array<int8_t, 256> t{};
        t.fill(-1);
        for (int i = 0; i < 26; ++i) t[static_cast<unsigned char>('A' + i)] = static_cast<int8_t>(i);
        for (int i = 0; i < 26; ++i) t[static_cast<unsigned char>('a' + i)] = static_cast<int8_t>(26 + i);
        for (int i = 0; i < 10; ++i) t[static_cast<unsigned char>('0' + i)] = static_cast<int8_t>(52 + i);
        t[static_cast<unsigned char>('+')] = 62;
        t[static_cast<unsigned char>('/')] = 63;
        return t;
    }();

    std::vector<uint8_t> out;
    out.reserve((in.size() * 3) / 4);
    uint32_t val = 0;
    int valb = -8;
    for (unsigned char c : in) {
        if (c == '=') {
            break;
        }
        int8_t d = kTable[c];
        if (d == -1) {
            continue;
        }
        val = (val << 6) | static_cast<uint32_t>(d);
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

// Parse FLAC PICTURE block binary layout (also used by Vorbis METADATA_BLOCK_PICTURE).
bool ParseFlacPictureBlock(const uint8_t* data, size_t len, CoverArt& outArt, int& outPicType) {
    if (len < 32) {
        return false;
    }
    size_t pos = 0;
    uint32_t picType = ReadBE32(data + pos);
    pos += 4;
    uint32_t mimeLen = ReadBE32(data + pos);
    pos += 4;
    if (pos + mimeLen + 4 > len) {
        return false;
    }
    std::string mime(reinterpret_cast<const char*>(data + pos), mimeLen);
    pos += mimeLen;
    uint32_t descLen = ReadBE32(data + pos);
    pos += 4;
    if (pos + descLen + 20 > len) {
        return false;
    }
    pos += descLen;
    pos += 16; // width, height, depth, colors
    uint32_t dataLen = ReadBE32(data + pos);
    pos += 4;
    if (dataLen == 0 || pos + dataLen > len) {
        return false;
    }
    outPicType = static_cast<int>(picType);
    outArt.mimeType = std::move(mime);
    outArt.data.assign(data + pos, data + pos + dataLen);
    outArt.hash = HashBytes(outArt.data.data(), outArt.data.size());
    return outArt.IsValid();
}

void ApplyVorbisComment(const std::string& keyUpper, const std::string& value, TrackInfo& info,
                        CoverArt* coverOut, int* bestCoverPriority) {
    if (keyUpper == "TITLE") {
        if (info.title.empty()) info.title = value;
    } else if (keyUpper == "ARTIST") {
        if (info.artist.empty()) info.artist = value;
    } else if (keyUpper == "ALBUMARTIST" || keyUpper == "ALBUM ARTIST") {
        if (info.albumArtist.empty()) info.albumArtist = value;
    } else if (keyUpper == "ALBUM") {
        if (info.album.empty()) info.album = value;
    } else if (keyUpper == "DATE" || keyUpper == "YEAR" || keyUpper == "ORIGINALDATE") {
        if (info.year == 0) info.year = ParseYear(value);
    } else if (keyUpper == "TRACKNUMBER" || keyUpper == "TRACK") {
        if (info.trackNumber == 0) info.trackNumber = ParseLeadingInt(value);
    } else if (keyUpper == "DISCNUMBER" || keyUpper == "DISC") {
        if (info.discNumber == 0) info.discNumber = ParseLeadingInt(value);
    } else if (keyUpper == "GENRE") {
        if (info.genre.empty()) info.genre = value;
    } else if (keyUpper == "METADATA_BLOCK_PICTURE" && coverOut && bestCoverPriority) {
        auto decoded = Base64Decode(value);
        CoverArt candidate;
        int picType = 0;
        if (ParseFlacPictureBlock(decoded.data(), decoded.size(), candidate, picType)) {
            int priority = (picType == 3) ? 2 : 1;
            if (priority > *bestCoverPriority) {
                *coverOut = std::move(candidate);
                *bestCoverPriority = priority;
            }
        }
    }
}

void ParseVorbisCommentBlock(const uint8_t* data, size_t len, TrackInfo& info,
                             CoverArt* coverOut, int* bestCoverPriority) {
    if (len < 8) {
        return;
    }
    size_t pos = 0;
    uint32_t vendorLen = ReadLE32(data + pos);
    pos += 4;
    if (pos + vendorLen + 4 > len) {
        return;
    }
    pos += vendorLen;
    uint32_t commentCount = ReadLE32(data + pos);
    pos += 4;

    for (uint32_t i = 0; i < commentCount && pos + 4 <= len; ++i) {
        uint32_t cLen = ReadLE32(data + pos);
        pos += 4;
        if (pos + cLen > len) {
            break;
        }
        std::string entry(reinterpret_cast<const char*>(data + pos), cLen);
        pos += cLen;
        auto eq = entry.find('=');
        if (eq == std::string::npos || eq == 0) {
            continue;
        }
        std::string key = entry.substr(0, eq);
        for (char& ch : key) {
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        }
        std::string val = TrimWhitespace(entry.substr(eq + 1));
        ApplyVorbisComment(key, val, info, coverOut, bestCoverPriority);
    }
}

// ---------- ID3v2 / ID3v1 / MP3 ----------

bool ParseId3v2AtStreamPos(std::ifstream& in, std::streamoff startOffset, TrackInfo* infoOut,
                           CoverArt* coverOut, std::streamoff* endOffsetOut) {
    in.clear();
    in.seekg(startOffset, std::ios::beg);
    uint8_t header[10];
    if (!in.read(reinterpret_cast<char*>(header), 10)) {
        return false;
    }
    if (header[0] != 'I' || header[1] != 'D' || header[2] != '3') {
        return false;
    }
    uint8_t major = header[3];
    if (major < 2 || major > 4) {
        return false;
    }
    uint8_t flags = header[5];
    uint32_t tagSize = ReadSynchsafe32(header + 6);
    if (endOffsetOut) {
        *endOffsetOut = startOffset + 10 + static_cast<std::streamoff>(tagSize);
    }

    // Cap safety limit (e.g. 64 MB)
    if (tagSize == 0 || tagSize > 64u * 1024u * 1024u) {
        return true;
    }

    bool headerUnsync = (flags & 0x80) != 0;
    bool hasExtHeader = (flags & 0x40) != 0;

    // If we don't need cover art, we can stream frames and skip APIC/PIC without reading megabytes!
    if (!coverOut && !headerUnsync) {
        std::streamoff pos = startOffset + 10;
        std::streamoff tagEnd = pos + static_cast<std::streamoff>(tagSize);

        if (hasExtHeader && major >= 3) {
            uint8_t extSizeBuf[4];
            if (in.read(reinterpret_cast<char*>(extSizeBuf), 4)) {
                uint32_t extSize = (major == 4) ? ReadSynchsafe32(extSizeBuf) : ReadBE32(extSizeBuf);
                if (major == 4 && extSize >= 4) {
                    pos += extSize;
                } else {
                    pos += 4 + extSize;
                }
            }
        }

        while (pos < tagEnd) {
            in.seekg(pos, std::ios::beg);
            std::string frameId;
            uint32_t frameSize = 0;
            uint16_t frameFlags = 0;
            size_t headerLen = (major == 2) ? 6 : 10;
            if (pos + static_cast<std::streamoff>(headerLen) > tagEnd) {
                break;
            }
            uint8_t fh[10];
            if (!in.read(reinterpret_cast<char*>(fh), static_cast<std::streamsize>(headerLen))) {
                break;
            }
            if (fh[0] == 0) {
                break; // padding
            }
            if (major == 2) {
                frameId.assign(reinterpret_cast<const char*>(fh), 3);
                frameSize = (static_cast<uint32_t>(fh[3]) << 16) |
                            (static_cast<uint32_t>(fh[4]) << 8) | fh[5];
            } else {
                frameId.assign(reinterpret_cast<const char*>(fh), 4);
                frameSize = (major == 4) ? ReadSynchsafe32(fh + 4) : ReadBE32(fh + 4);
                frameFlags = ReadBE16(fh + 8);
            }
            pos += static_cast<std::streamoff>(headerLen);
            if (frameSize == 0 || pos + static_cast<std::streamoff>(frameSize) > tagEnd) {
                break;
            }

            bool interesting = (frameId == "TIT2" || frameId == "TT2" ||
                                frameId == "TPE1" || frameId == "TP1" ||
                                frameId == "TPE2" || frameId == "TP2" ||
                                frameId == "TALB" || frameId == "TAL" ||
                                frameId == "TDRC" || frameId == "TYER" || frameId == "TYE" || frameId == "TDOR" ||
                                frameId == "TRCK" || frameId == "TRK" ||
                                frameId == "TPOS" || frameId == "TPA" ||
                                frameId == "TCON" || frameId == "TCO" ||
                                frameId == "TLEN");

            if (interesting && infoOut && frameSize <= 65536) {
                std::vector<uint8_t> payload(frameSize);
                if (in.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(frameSize))) {
                    size_t offset = 0;
                    if (major == 4) {
                        bool dataLenInd = (frameFlags & 0x0001) != 0;
                        bool frameUnsync = (frameFlags & 0x0002) != 0;
                        if (dataLenInd && payload.size() >= 4) {
                            offset = 4;
                        }
                        if (frameUnsync) {
                            auto cleaned = RemoveUnsync(payload.data() + offset, payload.size() - offset);
                            payload = std::move(cleaned);
                            offset = 0;
                        }
                    }
                    if (offset < payload.size()) {
                        uint8_t enc = payload[offset];
                        std::string text = DecodeId3Text(enc, payload.data() + offset + 1, payload.size() - offset - 1);
                        if (!text.empty()) {
                            if ((frameId == "TIT2" || frameId == "TT2") && infoOut->title.empty()) infoOut->title = text;
                            else if ((frameId == "TPE1" || frameId == "TP1") && infoOut->artist.empty()) infoOut->artist = text;
                            else if ((frameId == "TPE2" || frameId == "TP2") && infoOut->albumArtist.empty()) infoOut->albumArtist = text;
                            else if ((frameId == "TALB" || frameId == "TAL") && infoOut->album.empty()) infoOut->album = text;
                            else if ((frameId == "TDRC" || frameId == "TYER" || frameId == "TYE" || frameId == "TDOR") && infoOut->year == 0) infoOut->year = ParseYear(text);
                            else if ((frameId == "TRCK" || frameId == "TRK") && infoOut->trackNumber == 0) infoOut->trackNumber = ParseLeadingInt(text);
                            else if ((frameId == "TPOS" || frameId == "TPA") && infoOut->discNumber == 0) infoOut->discNumber = ParseLeadingInt(text);
                            else if ((frameId == "TCON" || frameId == "TCO") && infoOut->genre.empty()) infoOut->genre = text;
                            else if (frameId == "TLEN" && infoOut->durationSeconds == 0) {
                                int ms = ParseLeadingInt(text);
                                if (ms > 0) infoOut->durationSeconds = (ms + 500) / 1000;
                            }
                        }
                    }
                }
            }

            pos += static_cast<std::streamoff>(frameSize);
        }
        return true;
    }

    // Full read path (used for cover extraction or unsynced tags)
    std::vector<uint8_t> raw(tagSize);
    if (!in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(tagSize))) {
        return false;
    }
    if (headerUnsync && major < 4) {
        raw = RemoveUnsync(raw.data(), raw.size());
    }

    size_t pos = 0;
    if (hasExtHeader && major >= 3 && pos + 4 <= raw.size()) {
        uint32_t extSize = (major == 4) ? ReadSynchsafe32(raw.data() + pos) : ReadBE32(raw.data() + pos);
        if (major == 4 && extSize >= 4) {
            pos += extSize;
        } else {
            pos += 4 + extSize;
        }
    }

    int bestCoverPriority = 0;
    const size_t headerLen = (major == 2) ? 6 : 10;

    while (pos + headerLen <= raw.size()) {
        if (raw[pos] == 0) {
            break;
        }
        std::string frameId;
        uint32_t frameSize = 0;
        uint16_t frameFlags = 0;
        if (major == 2) {
            frameId.assign(reinterpret_cast<const char*>(raw.data() + pos), 3);
            frameSize = (static_cast<uint32_t>(raw[pos + 3]) << 16) |
                        (static_cast<uint32_t>(raw[pos + 4]) << 8) | raw[pos + 5];
        } else {
            frameId.assign(reinterpret_cast<const char*>(raw.data() + pos), 4);
            frameSize = (major == 4) ? ReadSynchsafe32(raw.data() + pos + 4) : ReadBE32(raw.data() + pos + 4);
            frameFlags = ReadBE16(raw.data() + pos + 8);
        }
        pos += headerLen;
        if (frameSize == 0 || pos + frameSize > raw.size()) {
            break;
        }

        const uint8_t* fdata = raw.data() + pos;
        size_t flen = frameSize;
        std::vector<uint8_t> unsyncedFrame;
        if (major == 4) {
            bool dataLenInd = (frameFlags & 0x0001) != 0;
            bool frameUnsync = ((frameFlags & 0x0002) != 0) || headerUnsync;
            if (dataLenInd && flen >= 4) {
                fdata += 4;
                flen -= 4;
            }
            if (frameUnsync) {
                unsyncedFrame = RemoveUnsync(fdata, flen);
                fdata = unsyncedFrame.data();
                flen = unsyncedFrame.size();
            }
        }

        if (infoOut && flen > 1 && frameId[0] == 'T') {
            std::string text = DecodeId3Text(fdata[0], fdata + 1, flen - 1);
            if (!text.empty()) {
                if ((frameId == "TIT2" || frameId == "TT2") && infoOut->title.empty()) infoOut->title = text;
                else if ((frameId == "TPE1" || frameId == "TP1") && infoOut->artist.empty()) infoOut->artist = text;
                else if ((frameId == "TPE2" || frameId == "TP2") && infoOut->albumArtist.empty()) infoOut->albumArtist = text;
                else if ((frameId == "TALB" || frameId == "TAL") && infoOut->album.empty()) infoOut->album = text;
                else if ((frameId == "TDRC" || frameId == "TYER" || frameId == "TYE" || frameId == "TDOR") && infoOut->year == 0) infoOut->year = ParseYear(text);
                else if ((frameId == "TRCK" || frameId == "TRK") && infoOut->trackNumber == 0) infoOut->trackNumber = ParseLeadingInt(text);
                else if ((frameId == "TPOS" || frameId == "TPA") && infoOut->discNumber == 0) infoOut->discNumber = ParseLeadingInt(text);
                else if ((frameId == "TCON" || frameId == "TCO") && infoOut->genre.empty()) infoOut->genre = text;
                else if (frameId == "TLEN" && infoOut->durationSeconds == 0) {
                    int ms = ParseLeadingInt(text);
                    if (ms > 0) infoOut->durationSeconds = (ms + 500) / 1000;
                }
            }
        } else if (coverOut && (frameId == "APIC" || frameId == "PIC") && flen > 8) {
            uint8_t enc = fdata[0];
            size_t p = 1;
            std::string mime;
            if (frameId == "PIC") {
                if (p + 3 < flen) {
                    mime.assign(reinterpret_cast<const char*>(fdata + p), 3);
                    p += 3;
                }
            } else {
                size_t mimeStart = p;
                while (p < flen && fdata[p] != 0) ++p;
                mime.assign(reinterpret_cast<const char*>(fdata + mimeStart), p - mimeStart);
                if (p < flen) ++p; // null terminator
            }
            if (p < flen) {
                uint8_t picType = fdata[p++];
                // Skip description (1-byte null for enc 0/3, 2-byte null for enc 1/2)
                if (enc == 1 || enc == 2) {
                    while (p + 1 < flen) {
                        if (fdata[p] == 0 && fdata[p + 1] == 0) {
                            p += 2;
                            break;
                        }
                        p += 2;
                    }
                } else {
                    while (p < flen && fdata[p] != 0) ++p;
                    if (p < flen) ++p;
                }

                if (p < flen) {
                    size_t imgLen = flen - p;
                    int priority = (picType == 3) ? 2 : 1;
                    if (imgLen > 16 && priority > bestCoverPriority) {
                        coverOut->mimeType = std::move(mime);
                        coverOut->data.assign(fdata + p, fdata + flen);
                        coverOut->hash = HashBytes(coverOut->data.data(), coverOut->data.size());
                        bestCoverPriority = priority;
                    }
                }
            }
        }

        pos += frameSize;
    }

    return true;
}

void ParseId3v1(std::ifstream& in, std::streamoff fileSize, TrackInfo& info) {
    if (fileSize < 128) {
        return;
    }
    in.clear();
    in.seekg(fileSize - 128, std::ios::beg);
    uint8_t tag[128];
    if (!in.read(reinterpret_cast<char*>(tag), 128)) {
        return;
    }
    if (tag[0] != 'T' || tag[1] != 'A' || tag[2] != 'G') {
        return;
    }
    if (info.title.empty()) info.title = DecodeLatin1(tag + 3, 30);
    if (info.artist.empty()) info.artist = DecodeLatin1(tag + 33, 30);
    if (info.album.empty()) info.album = DecodeLatin1(tag + 63, 30);
    if (info.year == 0) info.year = ParseYear(DecodeLatin1(tag + 93, 4));
    if (info.trackNumber == 0 && tag[125] == 0 && tag[126] != 0) {
        info.trackNumber = static_cast<int>(tag[126]);
    }
}

int EstimateMp3Duration(std::ifstream& in, std::streamoff audioStart, std::streamoff fileSize) {
    if (audioStart >= fileSize) {
        return 0;
    }
    in.clear();
    in.seekg(audioStart, std::ios::beg);
    const size_t scanLen = static_cast<size_t>(std::min<std::streamoff>(16384, fileSize - audioStart));
    std::vector<uint8_t> buf(scanLen);
    if (!in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(scanLen))) {
        return 0;
    }

    static const int kBitratesV1L3[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
    static const int kBitratesV2L3[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
    static const int kSampleRates[4][4] = {
        {11025, 12000, 8000, 0},  // MPEG 2.5
        {0, 0, 0, 0},             // reserved
        {22050, 24000, 16000, 0}, // MPEG 2
        {44100, 48000, 32000, 0}  // MPEG 1
    };

    for (size_t i = 0; i + 4 <= buf.size(); ++i) {
        if (buf[i] != 0xFF || (buf[i + 1] & 0xE0) != 0xE0) {
            continue;
        }
        int version = (buf[i + 1] >> 3) & 0x03;
        int layer = (buf[i + 1] >> 1) & 0x03;
        int bitrateIdx = (buf[i + 2] >> 4) & 0x0F;
        int sampleIdx = (buf[i + 2] >> 2) & 0x03;
        int channelMode = (buf[i + 3] >> 6) & 0x03;
        if (version == 1 || layer != 1 || bitrateIdx == 0 || bitrateIdx == 15 || sampleIdx == 3) {
            continue;
        }
        int sampleRate = kSampleRates[version][sampleIdx];
        if (sampleRate == 0) {
            continue;
        }
        int samplesPerFrame = (version == 3) ? 1152 : 576;

        // Check Xing/Info VBR header
        size_t sideInfoLen = (version == 3) ? (channelMode == 3 ? 17 : 32) : (channelMode == 3 ? 9 : 17);
        size_t xingPos = i + 4 + sideInfoLen;
        if (xingPos + 12 <= buf.size()) {
            if ((std::memcmp(buf.data() + xingPos, "Xing", 4) == 0 ||
                 std::memcmp(buf.data() + xingPos, "Info", 4) == 0)) {
                uint32_t xflags = ReadBE32(buf.data() + xingPos + 4);
                if ((xflags & 0x01) != 0) {
                    uint32_t frames = ReadBE32(buf.data() + xingPos + 8);
                    return static_cast<int>((static_cast<uint64_t>(frames) * samplesPerFrame) / sampleRate);
                }
            }
        }
        // Check VBRI header
        size_t vbriPos = i + 4 + 32;
        if (vbriPos + 18 <= buf.size() && std::memcmp(buf.data() + vbriPos, "VBRI", 4) == 0) {
            uint32_t frames = ReadBE32(buf.data() + vbriPos + 14);
            return static_cast<int>((static_cast<uint64_t>(frames) * samplesPerFrame) / sampleRate);
        }

        // CBR estimate
        int bitrateKbps = (version == 3) ? kBitratesV1L3[bitrateIdx] : kBitratesV2L3[bitrateIdx];
        if (bitrateKbps > 0) {
            std::streamoff audioBytes = fileSize - audioStart - static_cast<std::streamoff>(i);
            if (audioBytes > 0) {
                return static_cast<int>((audioBytes * 8) / (bitrateKbps * 1000));
            }
        }
        break;
    }
    return 0;
}

void ParseMp3(std::ifstream& in, std::streamoff fileSize, TrackInfo* infoOut, CoverArt* coverOut) {
    std::streamoff audioStart = 0;
    ParseId3v2AtStreamPos(in, 0, infoOut, coverOut, &audioStart);
    if (infoOut) {
        ParseId3v1(in, fileSize, *infoOut);
        if (infoOut->durationSeconds == 0) {
            infoOut->durationSeconds = EstimateMp3Duration(in, audioStart, fileSize);
        }
    }
}

// ---------- FLAC ----------

void ParseFlac(std::ifstream& in, TrackInfo* infoOut, CoverArt* coverOut) {
    in.clear();
    in.seekg(0, std::ios::beg);
    uint8_t magic[4];
    if (!in.read(reinterpret_cast<char*>(magic), 4)) {
        return;
    }
    // Some FLAC files have an ID3v2 header prepended
    if (magic[0] == 'I' && magic[1] == 'D' && magic[2] == '3') {
        std::streamoff afterId3 = 0;
        ParseId3v2AtStreamPos(in, 0, infoOut, coverOut, &afterId3);
        in.clear();
        in.seekg(afterId3, std::ios::beg);
        if (!in.read(reinterpret_cast<char*>(magic), 4)) {
            return;
        }
    }
    if (std::memcmp(magic, "fLaC", 4) != 0) {
        return;
    }

    int bestCoverPriority = (coverOut && coverOut->IsValid()) ? 1 : 0;
    bool lastBlock = false;
    while (!lastBlock && in) {
        uint8_t bh[4];
        if (!in.read(reinterpret_cast<char*>(bh), 4)) {
            break;
        }
        lastBlock = (bh[0] & 0x80) != 0;
        uint8_t blockType = bh[0] & 0x7F;
        uint32_t blockLen = (static_cast<uint32_t>(bh[1]) << 16) |
                            (static_cast<uint32_t>(bh[2]) << 8) | bh[3];

        if (blockType == 0 && infoOut && blockLen >= 18) {
            // STREAMINFO
            std::vector<uint8_t> buf(blockLen);
            if (!in.read(reinterpret_cast<char*>(buf.data()), blockLen)) break;
            uint32_t sampleRate = (static_cast<uint32_t>(buf[10]) << 12) |
                                  (static_cast<uint32_t>(buf[11]) << 4) |
                                  (buf[12] >> 4);
            uint64_t totalSamples = (static_cast<uint64_t>(buf[13] & 0x0F) << 32) |
                                    ReadBE32(buf.data() + 14);
            if (sampleRate > 0 && totalSamples > 0) {
                infoOut->durationSeconds = static_cast<int>((totalSamples + sampleRate / 2) / sampleRate);
            }
        } else if (blockType == 4 && blockLen <= 16u * 1024u * 1024u) {
            // VORBIS_COMMENT
            std::vector<uint8_t> buf(blockLen);
            if (!in.read(reinterpret_cast<char*>(buf.data()), blockLen)) break;
            TrackInfo dummy;
            ParseVorbisCommentBlock(buf.data(), buf.size(), infoOut ? *infoOut : dummy,
                                    coverOut, &bestCoverPriority);
        } else if (blockType == 6 && coverOut && blockLen <= 32u * 1024u * 1024u) {
            // PICTURE
            std::vector<uint8_t> buf(blockLen);
            if (!in.read(reinterpret_cast<char*>(buf.data()), blockLen)) break;
            CoverArt candidate;
            int picType = 0;
            if (ParseFlacPictureBlock(buf.data(), buf.size(), candidate, picType)) {
                int priority = (picType == 3) ? 2 : 1;
                if (priority > bestCoverPriority) {
                    *coverOut = std::move(candidate);
                    bestCoverPriority = priority;
                }
            }
        } else {
            in.seekg(static_cast<std::streamoff>(blockLen), std::ios::cur);
        }
    }
}

// ---------- Ogg Vorbis / Opus ----------

void ParseOgg(std::ifstream& in, std::streamoff fileSize, TrackInfo* infoOut, CoverArt* coverOut) {
    in.clear();
    in.seekg(0, std::ios::beg);

    std::vector<uint8_t> currentPacket;
    uint32_t sampleRate = 0;
    bool isOpus = false;
    bool parsedComments = false;
    int pagesRead = 0;
    int bestCoverPriority = 0;

    auto processPacket = [&](const std::vector<uint8_t>& pkt) {
        if (pkt.size() >= 16 && std::memcmp(pkt.data(), "\x01vorbis", 7) == 0) {
            sampleRate = ReadLE32(pkt.data() + 12);
        } else if (pkt.size() >= 19 && std::memcmp(pkt.data(), "OpusHead", 8) == 0) {
            isOpus = true;
            sampleRate = 48000;
        } else if (pkt.size() > 7 && std::memcmp(pkt.data(), "\x03vorbis", 7) == 0) {
            TrackInfo dummy;
            ParseVorbisCommentBlock(pkt.data() + 7, pkt.size() - 7,
                                    infoOut ? *infoOut : dummy, coverOut, &bestCoverPriority);
            parsedComments = true;
        } else if (pkt.size() > 8 && std::memcmp(pkt.data(), "OpusTags", 8) == 0) {
            isOpus = true;
            if (sampleRate == 0) sampleRate = 48000;
            TrackInfo dummy;
            ParseVorbisCommentBlock(pkt.data() + 8, pkt.size() - 8,
                                    infoOut ? *infoOut : dummy, coverOut, &bestCoverPriority);
            parsedComments = true;
        }
    };

    while (!parsedComments && pagesRead < 128 && in) {
        uint8_t hdr[27];
        if (!in.read(reinterpret_cast<char*>(hdr), 27)) break;
        if (std::memcmp(hdr, "OggS", 4) != 0) break;
        ++pagesRead;

        uint8_t numSegments = hdr[26];
        std::vector<uint8_t> segTable(numSegments);
        if (numSegments > 0 && !in.read(reinterpret_cast<char*>(segTable.data()), numSegments)) break;

        for (uint8_t segLen : segTable) {
            size_t oldSize = currentPacket.size();
            if (oldSize + segLen > 32u * 1024u * 1024u) {
                return;
            }
            currentPacket.resize(oldSize + segLen);
            if (segLen > 0 && !in.read(reinterpret_cast<char*>(currentPacket.data() + oldSize), segLen)) {
                return;
            }
            if (segLen < 255) {
                processPacket(currentPacket);
                currentPacket.clear();
                if (parsedComments) break;
            }
        }
    }

    // Duration from last OggS page granule position
    if (infoOut && sampleRate > 0 && fileSize > 27) {
        const size_t tailSize = static_cast<size_t>(std::min<std::streamoff>(65536, fileSize));
        in.clear();
        in.seekg(fileSize - static_cast<std::streamoff>(tailSize), std::ios::beg);
        std::vector<uint8_t> tail(tailSize);
        if (in.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(tailSize))) {
            for (size_t i = tailSize - 27; ; --i) {
                if (std::memcmp(tail.data() + i, "OggS", 4) == 0) {
                    uint64_t granule = ReadLE64(tail.data() + i + 6);
                    if (granule != 0xFFFFFFFFFFFFFFFFULL && granule > 0) {
                        infoOut->durationSeconds = static_cast<int>((granule + sampleRate / 2) / sampleRate);
                        break;
                    }
                }
                if (i == 0) break;
            }
        }
    }
    (void)isOpus;
}

// ---------- MP4 / M4A (ISO BMFF) ----------

void ParseMp4Ilst(const uint8_t* data, size_t len, TrackInfo* infoOut, CoverArt* coverOut) {
    size_t pos = 0;
    while (pos + 8 <= len) {
        uint32_t atomSize = ReadBE32(data + pos);
        if (atomSize < 8 || pos + atomSize > len) break;
        const char* type = reinterpret_cast<const char*>(data + pos + 4);

        // Inside each ilst item, find the "data" sub-atom
        size_t subPos = pos + 8;
        size_t itemEnd = pos + atomSize;
        while (subPos + 16 <= itemEnd) {
            uint32_t subSize = ReadBE32(data + subPos);
            if (subSize < 16 || subPos + subSize > itemEnd) break;
            if (std::memcmp(data + subPos + 4, "data", 4) == 0) {
                uint32_t dataType = ReadBE32(data + subPos + 8);
                const uint8_t* val = data + subPos + 16;
                size_t valLen = subSize - 16;

                if (infoOut) {
                    if (std::memcmp(type, "\xA9" "nam", 4) == 0 && infoOut->title.empty()) {
                        infoOut->title = TrimWhitespace(std::string(reinterpret_cast<const char*>(val), valLen));
                    } else if (std::memcmp(type, "\xA9" "ART", 4) == 0 && infoOut->artist.empty()) {
                        infoOut->artist = TrimWhitespace(std::string(reinterpret_cast<const char*>(val), valLen));
                    } else if (std::memcmp(type, "aART", 4) == 0 && infoOut->albumArtist.empty()) {
                        infoOut->albumArtist = TrimWhitespace(std::string(reinterpret_cast<const char*>(val), valLen));
                    } else if (std::memcmp(type, "\xA9" "alb", 4) == 0 && infoOut->album.empty()) {
                        infoOut->album = TrimWhitespace(std::string(reinterpret_cast<const char*>(val), valLen));
                    } else if (std::memcmp(type, "\xA9" "day", 4) == 0 && infoOut->year == 0) {
                        infoOut->year = ParseYear(std::string(reinterpret_cast<const char*>(val), valLen));
                    } else if (std::memcmp(type, "\xA9" "gen", 4) == 0 && infoOut->genre.empty()) {
                        infoOut->genre = TrimWhitespace(std::string(reinterpret_cast<const char*>(val), valLen));
                    } else if (std::memcmp(type, "trkn", 4) == 0 && valLen >= 4 && infoOut->trackNumber == 0) {
                        infoOut->trackNumber = static_cast<int>(ReadBE16(val + 2));
                    } else if (std::memcmp(type, "disk", 4) == 0 && valLen >= 4 && infoOut->discNumber == 0) {
                        infoOut->discNumber = static_cast<int>(ReadBE16(val + 2));
                    }
                }
                if (coverOut && !coverOut->IsValid() && std::memcmp(type, "covr", 4) == 0 && valLen > 16) {
                    coverOut->mimeType = (dataType == 14) ? "image/png" : "image/jpeg";
                    coverOut->data.assign(val, val + valLen);
                    coverOut->hash = HashBytes(coverOut->data.data(), coverOut->data.size());
                }
            }
            subPos += subSize;
        }
        pos += atomSize;
    }
}

void ParseMp4Container(std::ifstream& in, std::streamoff start, std::streamoff end,
                       TrackInfo* infoOut, CoverArt* coverOut, int depth) {
    if (depth > 8) return;
    std::streamoff pos = start;
    while (pos + 8 <= end) {
        in.clear();
        in.seekg(pos, std::ios::beg);
        uint8_t hdr[8];
        if (!in.read(reinterpret_cast<char*>(hdr), 8)) break;
        uint64_t boxSize = ReadBE32(hdr);
        std::string type(reinterpret_cast<const char*>(hdr + 4), 4);
        std::streamoff headerLen = 8;
        if (boxSize == 1) {
            uint8_t ext[8];
            if (!in.read(reinterpret_cast<char*>(ext), 8)) break;
            boxSize = ReadBE64(ext);
            headerLen = 16;
        } else if (boxSize == 0) {
            boxSize = static_cast<uint64_t>(end - pos);
        }
        if (boxSize < static_cast<uint64_t>(headerLen) ||
            pos + static_cast<std::streamoff>(boxSize) > end) {
            break;
        }

        std::streamoff contentStart = pos + headerLen;
        std::streamoff contentEnd = pos + static_cast<std::streamoff>(boxSize);

        if (type == "moov" || type == "udta") {
            ParseMp4Container(in, contentStart, contentEnd, infoOut, coverOut, depth + 1);
        } else if (type == "meta") {
            // FullBox: 4-byte version+flags before children
            if (contentStart + 4 <= contentEnd) {
                ParseMp4Container(in, contentStart + 4, contentEnd, infoOut, coverOut, depth + 1);
            }
        } else if (type == "mvhd" && infoOut && infoOut->durationSeconds == 0) {
            uint8_t mvhd[32];
            size_t toRead = static_cast<size_t>(std::min<std::streamoff>(32, contentEnd - contentStart));
            if (toRead >= 20 && in.read(reinterpret_cast<char*>(mvhd), static_cast<std::streamsize>(toRead))) {
                uint8_t version = mvhd[0];
                if (version == 0 && toRead >= 20) {
                    uint32_t timescale = ReadBE32(mvhd + 12);
                    uint32_t duration = ReadBE32(mvhd + 16);
                    if (timescale > 0) {
                        infoOut->durationSeconds = static_cast<int>((static_cast<uint64_t>(duration) + timescale / 2) / timescale);
                    }
                } else if (version == 1 && toRead >= 32) {
                    uint32_t timescale = ReadBE32(mvhd + 20);
                    uint64_t duration = ReadBE64(mvhd + 24);
                    if (timescale > 0) {
                        infoOut->durationSeconds = static_cast<int>((duration + timescale / 2) / timescale);
                    }
                }
            }
        } else if (type == "ilst") {
            std::streamoff ilstLen = contentEnd - contentStart;
            if (ilstLen > 0 && ilstLen <= 32 * 1024 * 1024) {
                std::vector<uint8_t> buf(static_cast<size_t>(ilstLen));
                if (in.read(reinterpret_cast<char*>(buf.data()), ilstLen)) {
                    ParseMp4Ilst(buf.data(), buf.size(), infoOut, coverOut);
                }
            }
        }

        pos = contentEnd;
    }
}

// ---------- WAV / RIFF ----------

void ParseWav(std::ifstream& in, std::streamoff fileSize, TrackInfo* infoOut, CoverArt* coverOut) {
    in.clear();
    in.seekg(0, std::ios::beg);
    uint8_t hdr[12];
    if (!in.read(reinterpret_cast<char*>(hdr), 12)) return;
    if (std::memcmp(hdr, "RIFF", 4) != 0 || std::memcmp(hdr + 8, "WAVE", 4) != 0) return;

    uint32_t byteRate = 0;
    uint32_t dataSize = 0;
    std::streamoff pos = 12;

    while (pos + 8 <= fileSize) {
        in.clear();
        in.seekg(pos, std::ios::beg);
        uint8_t ch[8];
        if (!in.read(reinterpret_cast<char*>(ch), 8)) break;
        std::string id(reinterpret_cast<const char*>(ch), 4);
        uint32_t sz = ReadLE32(ch + 4);
        std::streamoff chunkData = pos + 8;
        if (chunkData + static_cast<std::streamoff>(sz) > fileSize) break;

        if (id == "fmt " && sz >= 16) {
            uint8_t fmt[16];
            if (in.read(reinterpret_cast<char*>(fmt), 16)) {
                byteRate = ReadLE32(fmt + 8);
            }
        } else if (id == "data") {
            dataSize = sz;
        } else if ((id == "id3 " || id == "ID3 ") && sz >= 10) {
            ParseId3v2AtStreamPos(in, chunkData, infoOut, coverOut, nullptr);
        } else if (id == "LIST" && sz >= 4 && sz <= 1024 * 1024 && infoOut) {
            std::vector<uint8_t> buf(sz);
            if (in.read(reinterpret_cast<char*>(buf.data()), sz) && std::memcmp(buf.data(), "INFO", 4) == 0) {
                size_t p = 4;
                while (p + 8 <= buf.size()) {
                    std::string sid(reinterpret_cast<const char*>(buf.data() + p), 4);
                    uint32_t ssz = ReadLE32(buf.data() + p + 4);
                    p += 8;
                    if (p + ssz > buf.size()) break;
                    std::string val = DecodeLatin1(buf.data() + p, ssz);
                    if (!val.empty()) {
                        if (sid == "INAM" && infoOut->title.empty()) infoOut->title = val;
                        else if (sid == "IART" && infoOut->artist.empty()) infoOut->artist = val;
                        else if (sid == "IPRD" && infoOut->album.empty()) infoOut->album = val;
                        else if (sid == "ICRD" && infoOut->year == 0) infoOut->year = ParseYear(val);
                        else if (sid == "ITRK" && infoOut->trackNumber == 0) infoOut->trackNumber = ParseLeadingInt(val);
                        else if (sid == "IGNR" && infoOut->genre.empty()) infoOut->genre = val;
                    }
                    p += ssz + (ssz & 1);
                }
            }
        }

        pos = chunkData + static_cast<std::streamoff>(sz) + (sz & 1);
    }

    if (infoOut && infoOut->durationSeconds == 0 && byteRate > 0 && dataSize > 0) {
        infoOut->durationSeconds = static_cast<int>((static_cast<uint64_t>(dataSize) + byteRate / 2) / byteRate);
    }
}

void ApplyFilenameFallback(TrackInfo& info) {
    if (!info.title.empty()) {
        return;
    }
    std::string stem = PathToUtf8(info.filePath.stem());
    // Parse leading track number like "01 - Title" or "01. Title" or "1 Title"
    size_t i = 0;
    while (i < stem.size() && std::isdigit(static_cast<unsigned char>(stem[i]))) {
        ++i;
    }
    if (i > 0 && i <= 3 && i < stem.size()) {
        size_t j = i;
        while (j < stem.size() && (stem[j] == '.' || stem[j] == '-' || stem[j] == ' ' || stem[j] == '_')) {
            ++j;
        }
        if (j > i && j < stem.size()) {
            if (info.trackNumber == 0) {
                info.trackNumber = std::atoi(stem.substr(0, i).c_str());
            }
            info.title = TrimWhitespace(stem.substr(j));
            return;
        }
    }
    info.title = TrimWhitespace(stem);
}

CoverArt TryReadFolderCoverArt(const fs::path& trackPath) {
    CoverArt art;
    std::error_code ec;
    fs::path dir = trackPath.parent_path();
    if (dir.empty() || !fs::exists(dir, ec)) {
        return art;
    }

    static const std::array<const char*, 5> kPreferredNames = {
        "cover", "folder", "front", "album", "artwork"
    };
    static const std::array<const char*, 6> kImageExts = {
        ".jpg", ".jpeg", ".png", ".webp", ".bmp", ".gif"
    };

    fs::path bestMatch;
    int bestRank = 999;

    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string ext = ToLowerAscii(PathToUtf8(entry.path().extension()));
        if (std::find(kImageExts.begin(), kImageExts.end(), ext) == kImageExts.end()) {
            continue;
        }
        std::string stem = ToLowerAscii(PathToUtf8(entry.path().stem()));
        for (size_t idx = 0; idx < kPreferredNames.size(); ++idx) {
            if (stem == kPreferredNames[idx] && static_cast<int>(idx) < bestRank) {
                bestRank = static_cast<int>(idx);
                bestMatch = entry.path();
            }
        }
    }

    if (!bestMatch.empty()) {
        std::ifstream f(bestMatch, std::ios::binary | std::ios::ate);
        if (f) {
            std::streamoff sz = f.tellg();
            if (sz > 16 && sz <= 16 * 1024 * 1024) {
                f.seekg(0, std::ios::beg);
                art.data.resize(static_cast<size_t>(sz));
                if (f.read(reinterpret_cast<char*>(art.data.data()), sz)) {
                    art.hash = HashBytes(art.data.data(), art.data.size());
                    std::string ext = ToLowerAscii(PathToUtf8(bestMatch.extension()));
                    art.mimeType = (ext == ".png") ? "image/png" : "image/jpeg";
                } else {
                    art.data.clear();
                }
            }
        }
    }
    return art;
}

} // namespace

uint64_t HashBytes(const uint8_t* data, size_t size) {
    if (!data || size == 0) {
        return 0;
    }
    uint64_t h = kFnvOffsetBasis;
    for (size_t i = 0; i < size; ++i) {
        h ^= data[i];
        h *= kFnvPrime;
    }
    return h == 0 ? 1 : h;
}

std::string FormatDurationSeconds(int totalSeconds) {
    if (totalSeconds <= 0) {
        return {};
    }
    int hours = totalSeconds / 3600;
    int mins = (totalSeconds % 3600) / 60;
    int secs = totalSeconds % 60;
    char buf[32];
    if (hours > 0) {
        std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", hours, mins, secs);
    } else {
        std::snprintf(buf, sizeof(buf), "%d:%02d", mins, secs);
    }
    return buf;
}

std::string TrackInfo::EffectiveTitle() const {
    if (!title.empty()) return title;
    return PathToUtf8(filePath.stem());
}

std::string TrackInfo::EffectiveArtist() const {
    if (!artist.empty()) return artist;
    if (!albumArtist.empty()) return albumArtist;
    return "Unknown Artist";
}

std::string TrackInfo::LibraryArtist() const {
    if (!albumArtist.empty()) return albumArtist;
    if (!artist.empty()) return artist;
    return "Unknown Artist";
}

std::string TrackInfo::EffectiveAlbum() const {
    if (!album.empty()) return album;
    return "Unknown Album";
}

std::string TrackInfo::FormatAlbumLabel() const {
    std::string alb = EffectiveAlbum();
    if (year > 0) {
        return std::to_string(year) + " - " + alb;
    }
    return alb;
}

std::string TrackInfo::FormatTrackLabel() const {
    std::string t = EffectiveTitle();
    if (trackNumber > 0) {
        return std::to_string(trackNumber) + ". " + t;
    }
    return t;
}

std::string TrackInfo::FormattedDuration() const {
    return FormatDurationSeconds(durationSeconds);
}

bool IsAudioFile(const fs::path& path) {
    std::string ext = ToLowerAscii(PathToUtf8(path.extension()));
    static const std::array<const char*, 12> kExts = {
        ".mp3", ".flac", ".ogg", ".oga", ".opus", ".m4a", ".mp4", ".aac", ".alac", ".wav", ".aiff", ".aif"
    };
    return std::find(kExts.begin(), kExts.end(), ext) != kExts.end();
}

TrackInfo ReadTrackMetadata(const fs::path& path) {
    TrackInfo info;
    info.filePath = path;

    std::string ext = ToLowerAscii(PathToUtf8(path.extension()));
    if (!ext.empty() && ext[0] == '.') {
        info.format = ext.substr(1);
        for (char& c : info.format) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
    }

    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (in) {
        std::streamoff fileSize = in.tellg();
        in.seekg(0, std::ios::beg);

        if (ext == ".mp3" || ext == ".aac") {
            ParseMp3(in, fileSize, &info, nullptr);
        } else if (ext == ".flac") {
            ParseFlac(in, &info, nullptr);
        } else if (ext == ".ogg" || ext == ".oga" || ext == ".opus") {
            ParseOgg(in, fileSize, &info, nullptr);
        } else if (ext == ".m4a" || ext == ".mp4" || ext == ".alac") {
            ParseMp4Container(in, 0, fileSize, &info, nullptr, 0);
        } else if (ext == ".wav") {
            ParseWav(in, fileSize, &info, nullptr);
        }
    }

    ApplyFilenameFallback(info);
    return info;
}

CoverArt ReadTrackCoverArt(const fs::path& path) {
    CoverArt art;
    std::string ext = ToLowerAscii(PathToUtf8(path.extension()));

    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (in) {
        std::streamoff fileSize = in.tellg();
        in.seekg(0, std::ios::beg);

        if (ext == ".mp3" || ext == ".aac") {
            ParseMp3(in, fileSize, nullptr, &art);
        } else if (ext == ".flac") {
            ParseFlac(in, nullptr, &art);
        } else if (ext == ".ogg" || ext == ".oga" || ext == ".opus") {
            ParseOgg(in, fileSize, nullptr, &art);
        } else if (ext == ".m4a" || ext == ".mp4" || ext == ".alac") {
            ParseMp4Container(in, 0, fileSize, nullptr, &art, 0);
        } else if (ext == ".wav") {
            ParseWav(in, fileSize, nullptr, &art);
        }
    }

    if (!art.IsValid()) {
        art = TryReadFolderCoverArt(path);
    }
    return art;
}

CoverArtCache::CoverArtCache(size_t maxEntries)
    : m_maxEntries(maxEntries > 0 ? maxEntries : 1) {}

std::shared_ptr<const CoverArt> CoverArtCache::Get(const fs::path& trackPath) {
    std::string key = MakePathLookupKey(trackPath);
    auto it = m_map.find(key);
    if (it != m_map.end()) {
        m_lru.splice(m_lru.begin(), m_lru, it->second);
        return it->second->second;
    }

    auto art = std::make_shared<CoverArt>(ReadTrackCoverArt(trackPath));
    m_lru.emplace_front(key, art);
    m_map[key] = m_lru.begin();

    while (m_lru.size() > m_maxEntries) {
        auto lastKey = m_lru.back().first;
        m_map.erase(lastKey);
        m_lru.pop_back();
    }
    return art;
}

void CoverArtCache::Clear() {
    m_lru.clear();
    m_map.clear();
}

} // namespace musync
