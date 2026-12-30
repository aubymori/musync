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
- **foobar2000 Integration (Windows only)**: Right-click any playlist in the **Playlists** tab and choose **Import to foobar2000** to import it into foobar2000's playlist library (updating an existing playlist of the same name in place).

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
