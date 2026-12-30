#!/usr/bin/env python3
"""
Creates a small, self-contained sample music library under test_env/sample_library/
(with valid ID3v2.3 tags, embedded PNG cover art, and .m3u8 playlists) and two
empty simulated device directories under test_env/devices/ for testing FTP sync.
"""

import pathlib
import struct
import zlib


def make_solid_png(width: int, height: int, rgb: tuple[int, int, int]) -> bytes:
    """Builds a minimal valid RGB PNG image in pure Python."""
    r, g, b = rgb
    row = b"\x00" + bytes([r, g, b]) * width
    raw = row * height

    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(raw))
        + chunk(b"IEND", b"")
    )


def synchsafe(value: int) -> bytes:
    return bytes([
        (value >> 21) & 0x7F,
        (value >> 14) & 0x7F,
        (value >> 7) & 0x7F,
        value & 0x7F,
    ])


def id3_text_frame(frame_id: bytes, text: str) -> bytes:
    payload = b"\x03" + text.encode("utf-8")
    return frame_id + struct.pack(">I", len(payload)) + b"\x00\x00" + payload


def id3_apic_frame(png_bytes: bytes) -> bytes:
    body = b"\x00image/png\x00\x03\x00" + png_bytes
    return b"APIC" + struct.pack(">I", len(body)) + b"\x00\x00" + body


def write_tagged_mp3(path: pathlib.Path, title: str, artist: str, album: str,
                     year: int, track: int, duration_sec: int, cover_png: bytes):
    path.parent.mkdir(parents=True, exist_ok=True)
    frames = b"".join([
        id3_text_frame(b"TIT2", title),
        id3_text_frame(b"TPE1", artist),
        id3_text_frame(b"TPE2", artist),
        id3_text_frame(b"TALB", album),
        id3_text_frame(b"TYER", str(year)),
        id3_text_frame(b"TRCK", str(track)),
        id3_text_frame(b"TLEN", str(duration_sec * 1000)),
        id3_apic_frame(cover_png),
    ])
    header = b"ID3\x03\x00\x00" + synchsafe(len(frames))
    # Append minimal dummy MPEG frame padding so file sizes vary realistically
    padding = bytes([0xFF, 0xFB, 0x90, 0x00]) + bytes(413)
    path.write_bytes(header + frames + padding)


def main():
    base = pathlib.Path(__file__).resolve().parent
    lib = base / "sample_library"
    lib.mkdir(parents=True, exist_ok=True)
    (base / "devices" / "device1").mkdir(parents=True, exist_ok=True)
    (base / "devices" / "device2").mkdir(parents=True, exist_ok=True)

    cover_grad = make_solid_png(128, 128, (186, 62, 140))     # Graduation magenta
    cover_drop = make_solid_png(128, 128, (164, 104, 48))    # College Dropout warm brown
    cover_disc = make_solid_png(128, 128, (32, 92, 178))     # Discovery cobalt blue
    cover_ram = make_solid_png(128, 128, (40, 44, 52))       # RAM dark charcoal
    cover_nuj = make_solid_png(128, 128, (54, 148, 112))     # Modal Soul teal

    tracks = [
        ("Kanye West/Graduation/01 - Good Morning.mp3",
         "Good Morning", "Kanye West", "Graduation", 2007, 1, 195, cover_grad),
        ("Kanye West/Graduation/02 - Champion.mp3",
         "Champion", "Kanye West", "Graduation", 2007, 2, 167, cover_grad),
        ("Kanye West/Graduation/03 - Stronger.mp3",
         "Stronger", "Kanye West", "Graduation", 2007, 3, 311, cover_grad),
        ("Kanye West/The College Dropout/01 - We Don't Care.mp3",
         "We Don't Care", "Kanye West", "The College Dropout", 2004, 1, 239, cover_drop),
        ("Daft Punk/Discovery/01 - One More Time.mp3",
         "One More Time", "Daft Punk", "Discovery", 2001, 1, 320, cover_disc),
        ("Daft Punk/Discovery/02 - Aerodynamic.mp3",
         "Aerodynamic", "Daft Punk", "Discovery", 2001, 2, 207, cover_disc),
        ("Daft Punk/Random Access Memories/01 - Give Life Back to Music.mp3",
         "Give Life Back to Music", "Daft Punk", "Random Access Memories", 2013, 1, 274, cover_ram),
        ("Nujabes/Modal Soul/01 - Feather.mp3",
         "Feather", "Nujabes", "Modal Soul", 2005, 1, 175, cover_nuj),
    ]

    for rel, title, artist, album, year, trk, dur, png in tracks:
        write_tagged_mp3(lib / rel, title, artist, album, year, trk, dur, png)

    (lib / "Favorites.m3u8").write_text(
        "#EXTM3U\n"
        "#EXTINF:195,Kanye West - Good Morning\n"
        "Kanye West/Graduation/01 - Good Morning.mp3\n"
        "#EXTINF:320,Daft Punk - One More Time\n"
        "Daft Punk/Discovery/01 - One More Time.mp3\n"
        "#EXTINF:175,Nujabes - Feather\n"
        "Nujabes/Modal Soul/01 - Feather.mp3\n",
        encoding="utf-8",
    )

    (lib / "Electronic & Chill.m3u8").write_text(
        "#EXTM3U\n"
        "#EXTINF:207,Daft Punk - Aerodynamic\n"
        "Daft Punk/Discovery/02 - Aerodynamic.mp3\n"
        "#EXTINF:274,Daft Punk - Give Life Back to Music\n"
        "Daft Punk/Random Access Memories/01 - Give Life Back to Music.mp3\n"
        "#EXTINF:175,Nujabes - Feather\n"
        "Nujabes/Modal Soul/01 - Feather.mp3\n",
        encoding="utf-8",
    )

    print(f"Created sample library at: {lib} ({len(tracks)} tracks, 2 playlists)")
    print(f"Created device roots at:   {base / 'devices' / 'device1'} and {base / 'devices' / 'device2'}")


if __name__ == "__main__":
    main()
