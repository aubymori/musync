> [!IMPORTANT]
> This program was made entirely by Gemini Neon. It is heavily opinionated and only made for my own use.
> I am releasing it in case someone else finds it useful or wants to fork it for their own use.
> It is completely untested on anything but Windows.

# musync

A cross-platform C++ playlist manager built with **CMake** and **wxWidgets**.

## Features

- **Customizable Music Library Folder**: Defaults to the OS music directory (`FOLDERID_Music` on Windows, `XDG_MUSIC_DIR` / `~/Music` on Linux, `~/Music` on macOS). Changeable via **File -> Change Music Library Folder...** and persisted across sessions.
- **Left Column (Split Vertically)**:
  - **Top Pane**: Displays the album cover of the currently selected track(s) whenever they share the same cover art, with track/selection metadata below.
  - **Bottom Pane (Tab Control)**:
    - **Playlists** tab: List view of all `.m3u8` playlists discovered recursively in the music library.
    - **Library** tab: Tree view organized by **Artist** (alphabetical) -> **Album** (chronological, e.g. `2007 - Graduation`) -> **Track** (track order, e.g. `1. Good Morning`).
- **Right Column (Split Horizontally)**:
  - Two identical playlist panes with a top header bar showing the playlist name (with `*` when there are unsaved changes), plus **Save** and **Close** buttons in the top right.
  - **Drag & Drop**:
    - Drag a playlist from the **Playlists** tab into either pane to load it.
    - Drag tracks (or albums/artists) from the **Library** tab or between/within playlist panes to insert or reorder at the exact drop position (with visual drop indicator).
  - **Full Editing Support**: `Delete`, Cut (`Ctrl+X`), Copy (`Ctrl+C`), Paste (`Ctrl+V`), Select All (`Ctrl+A`), Undo (`Ctrl+Z`), Redo (`Ctrl+Y`), Save (`Ctrl+S`), and context menus.
- **Built-in Audio Tag & Cover Art Reader**: Reads metadata and embedded/folder cover art from MP3 (ID3v2/v1), FLAC, Ogg Vorbis/Opus, MP4/M4A, and WAV files with zero extra external dependencies.
- **foobar2000 Integration (Windows only)**: Right-click any playlist in the **Playlists** tab and choose **Import to foobar2000** to import it into foobar2000's playlist library (updating an existing playlist of the same name in place; requires foobar2000 to be closed).
- **Multi-Device FTP Sync**: Manage multiple target devices (each with IP/host, port, remote device path, optional credentials, and optional extraneous-file cleanup) under **Sync -> FTP Devices...** (`Ctrl+Shift+Y`) to incrementally sync all tracks and `.m3u8` playlists from your host library.

## Building

### Prerequisites
- C++17 compiler (MSVC, GCC, or Clang)
- CMake 3.20+
- wxWidgets 3.2+ (on Windows, set `WXWIN` or `-DwxWidgets_ROOT_DIR=...`)

### Build Steps

```bash
cmake -B build
cmake --build build --config Release
```

Run tests:

```bash
ctest --test-dir build -C Release --output-on-failure
```

### Testing FTP Sync Locally

A smaller sample library and zero-dependency Python FTP server are provided in `test_env/`:

1. Generate the sample library (`test_env/sample_library/`) and simulated device folders:
   ```bash
   python test_env/setup_sample_library.py
   ```
2. Start two local test FTP servers (`127.0.0.1:2121` and `127.0.0.1:2122`):
   ```bash
   python test_env/local_ftp_server.py
   ```
3. In `musync`, choose **File -> Change Music Library Folder...** and select `test_env/sample_library`.
4. Open **Sync -> FTP Devices...**, add devices pointing to `127.0.0.1:2121` (path `/Music`) and `127.0.0.1:2122` (path `/storage/Music`), and click **Sync Checked Devices**.
