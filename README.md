<img alt="kWomo. Wake me if it skips." src="assets/kwomo-banner-readme.png" width="700">

# kWomo

A small, quick audio player. It plays files and playlists, with no gap between tracks, and everything else will be a
module you add if you want it. You get as much or as little as you desire.

The smaller you make the window, the simpler it becomes: title and time when it's tiny, bitrate and meters when
there's room.

kWomo runs on its own, on any desktop. It's also part of koWM, our window manager, and may pick up a few extras there, but
it will never need it.

**This is an early build (0.2.2).** Modules, skins and the welcome aren't in it yet.

## Build

You need CMake 3.16, a C++17 compiler and SDL3.

```bash
sudo apt install cmake g++ libsdl3-dev      # Debian 13 or newer, Ubuntu 25.04 or newer
cmake -S . -B build && cmake --build build -j
./build/kwomo ~/Music
```

To put it in your menu, with its icon:

```bash
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=$HOME/.local
cmake --build build -j && cmake --install build
```

`ctest --test-dir build` runs the tests. `./build/kwomo_tests ~/Music` also checks every track in a folder.

Used on Linux with Wayland and tested with X11. It is written to run on the BSDs and Haiku as well, and later Windows and macOS.

## Use

Drop files or folders on it, press **Add**, or name them on the command line. Opened with nothing named, it brings back the
last list. Drag tracks to reorder them.

| Key | Does |
|---|---|
| Space | Play or pause |
| Left, Right | Back or forward 5 seconds (30 with Shift) |
| Ctrl+Left, Ctrl+Right | Previous or next track |
| Up, Down, Enter | Pick a track, play it |
| Alt+Up, Alt+Down, Delete | Move or remove it |
| + and - | Volume |
| F | Fold the playlist away |
| Ctrl+O, Ctrl+S, Ctrl+Q | Add files, save the list, quit |
| Tab | Step through the buttons |

Plays MP3, FLAC and WAV, and shows the artist and title from their tags. Reads XSPF, M3U and M3U8 playlists. Saves XSPF,
or M3U8 if you give the file that ending. Files beside a playlist are named relative to it, so you can move them together.

## How it's put together

| File | Job |
|---|---|
| `src/Decoder` | Turns one file into sound |
| `src/Engine` | Reads ahead on its own thread and joins the tracks. Knows nothing about windows |
| `src/Tags` | Reads artist, title and album. Never writes to your music |
| `src/Playlist` | The list, and the files that hold one |
| `src/Canvas` | Draws boxes, icons and text, sharp at any screen density |
| `src/App` | The window. `Look` in `App.h` holds the colours a skin will set |

The sound card only ever takes from a five-second buffer, so a slow disk or network folder has time to recover. The tests
join two halves of a pure tone and fail if there is a click between them.

## Credits

[SDL3](https://libsdl.org) (zlib licence), [dr_libs](https://github.com/mackron/dr_libs) and
[stb_truetype and stb_image](https://github.com/nothings/stb) (public domain), and the
[Atkinson Hyperlegible](https://github.com/googlefonts/atkinson-hyperlegible-next) fonts from the Braille Institute (Open Font
License, in `assets/OFL.txt`). kWomo itself is MIT.

The name kWomo, its icon and its banner are Uncle Tallest Productions marks and are not covered by the MIT licence.
