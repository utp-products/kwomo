<img alt="kWomo. Wake me if it skips." src="assets/kwomo-banner-readme.png" width="700">

# kWomo

A small, quick audio player. It plays files and playlists, with no gap between tracks, and everything else is a
module you add if you want it. You get as much or as little as you desire.

The smaller you make the window, the simpler it becomes: title and time when it's tiny, bitrate and meters when
there's room.

kWomo runs on its own, on any Linux desktop. It's also part of koWM, our window manager, and may pick up a few extras there, but
it will never need it.

**This is an early build (0.9.0).** It has its first module. Skins and the welcome aren't in it yet.

## Install

On Debian 13 or Ubuntu 26.04, download the `.deb` made for yours from the releases page. Then, in the folder it landed in:

```bash
sudo apt update
sudo apt install ./kwomo_0.9.0_debian13_amd64.deb
```

It brings SDL3 and FFmpeg along if you don't have them, and puts kWomo in your menu. To remove it: `sudo apt remove kwomo`.

## Build

You need CMake 3.16, a C and C++17 compiler, and SDL3. For M4A, Ogg, Opus and WMA you also need pkg-config and FFmpeg's
development files; leave out the second line below if you don't want those.

```bash
sudo apt install cmake g++ libsdl3-dev      # Debian 13 or newer, Ubuntu 25.04 or newer
sudo apt install pkg-config libavformat-dev libavcodec-dev libavutil-dev
cmake -S . -B build && cmake --build build -j
./build/kwomo ~/Music
```

To put it in your menu, with its icon:

```bash
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=$HOME/.local
cmake --build build -j && cmake --install build
```

A copy in `~/.local` is the one that opens even if you install the package later. `which -a kwomo` lists every copy you have.

To make a `.deb` of your own, install `dpkg-dev` as well and run `sh packaging/deb.sh`. It fits the Debian or Ubuntu release you
run it on.

`ctest --test-dir build` runs the tests. `./build/kwomo_tests ~/Music` also checks every track in a folder.

Used on Linux with Wayland and tested with X11. It is written to run on the BSDs and Haiku as well, and later Windows and macOS.

## Modules

**FFmpeg** plays M4A, Ogg, Opus, WMA and more, using the FFmpeg already on your computer. It is built along with kWomo if
FFmpeg's development files are there (see Build).

Rebuild it when your system moves to a new major version of FFmpeg. Until you do, kWomo says the module didn't load and
still plays MP3, FLAC and WAV. `kwomo --modules` lists what it found. To leave it out, build with `-DKWOMO_FFMPEG=OFF`.

To write one, start from `include/kwomo_module.h`. It is plain C, so any language that can build a shared library will do;
`tests/module.c` is a complete one in under 50 lines. A module goes in the `modules` folder beside the program, in
`lib/kwomo/modules` where kWomo is installed, or in `~/.local/share/kwomo/modules`. It runs inside kWomo, so only add ones you
trust.

## Skins

Right-click anywhere but a song to see them; each one is tried on as you move over it. **T** steps through them. kWomo comes with
Receiver, Teal, Silver, Gunmetal and Amber, and five with some gear in the display: **Needles** has a pair of VU meters, **Tuner
dial** has a pointer you can drag to another part of the song, **Cassette
deck** and **Reel to reel** have tape that winds across as you listen, and **Boombox** has speakers that move.

To make your own, choose **Make your own...** in that menu. It copies the skin you have on into a short text file and shows
you where it is. Edit it, save it, and click back on kWomo to see it. Skins live in `~/.local/share/kwomo/skins`; to share one,
send the file, or open a pull request that adds it to `skins/`.

## Use

Drop files or folders on it, press **Add**, or name them on the command line. Opened with nothing named, it brings back
the last list. A single song opened by name plays without replacing that list; a playlist or folder takes its place. Drag
tracks to reorder them.

kWomo only ever reads your music. It writes its own settings and last list, and a playlist when you press **Save**.

| Key | Does |
|---|---|
| Space | Play or pause |
| Left, Right | Back or forward 5 seconds (30 with Shift) |
| Ctrl+Left, Ctrl+Right | Previous or next track |
| Up, Down, Enter | Pick a track, play it |
| Shift or Ctrl with a click, Shift+Up and Down, Ctrl+A | Pick several. While finding, Ctrl+A picks what was found |
| Alt+Up, Alt+Down, Delete | Move or remove what you picked |
| Right-click, Menu or Shift+F10 | Play, play next, remove, show in file manager, copy path |
| Ctrl+C | Copy the file path |
| + and - | Volume |
| F | Fold the playlist away |
| J or Ctrl+F | Find a song. Enter plays it, Escape goes back to the whole list |
| Ctrl+Z, Ctrl+Y | Undo and redo, up to 100 changes to the list |
| S | Shuffle |
| T, Shift+T | Next skin, the one before |
| R | Repeat the list, then one track, then off |
| Ctrl+O | Open a playlist or files in place of this list |
| Ctrl+Shift+O | Add to this list instead |
| Ctrl+N | Clear the list |
| Ctrl+S, Ctrl+Q | Save the list, quit |
| Tab | Step through the buttons |

Plays MP3, FLAC and WAV by itself, and shows the artist and title from their tags. Reads XSPF, M3U and M3U8 playlists. Saves XSPF,
or M3U8 if you give the file that ending. Files beside a playlist are named relative to it, so you can move them together.

**Find** looks for every word you type in the artist, title, album and file name. You don't need the accents: `bjork joga` finds
Björk's Jóga.

**Clear repeats** appears when the same file is listed twice in a row, and leaves one. A song that comes back later in the list is
left alone, and so are two different files of the same song.

## How it's put together

| File | Job |
|---|---|
| `src/Decoder` | Turns one file into sound |
| `src/Modules` | Finds modules and loads them |
| `modules/ffmpeg` | The FFmpeg module |
| `src/Engine` | Reads ahead on its own thread and joins the tracks. Knows nothing about windows |
| `src/Tags` | Reads artist, title and album. Never writes to your music |
| `src/Playlist` | The list, and the files that hold one |
| `src/Find` | Searches the list |
| `src/Canvas` | Draws boxes, icons and text, sharp at any screen density |
| `src/App` | The window |
| `src/Skin` | Reads skins. The ones that come with kWomo are in `skins/` |

The sound card only ever takes from a five-second buffer, so a slow disk or network folder has time to recover. The tests
join two halves of a pure tone and fail if there is a click between them.

## Credits

[SDL3](https://libsdl.org) (zlib licence), [dr_libs](https://github.com/mackron/dr_libs) and
[stb_truetype and stb_image](https://github.com/nothings/stb) (public domain), and the
[Atkinson Hyperlegible](https://github.com/googlefonts/atkinson-hyperlegible-next) fonts from the Braille Institute (Open Font
License, in `assets/OFL.txt`). kWomo itself is MIT.
The FFmpeg module calls [FFmpeg](https://ffmpeg.org) (LGPL 2.1 or later, or GPL, depending on how yours was built) and contains none of it.

The name kWomo, its icon and its banner are Uncle Tallest Productions marks and are not covered by the MIT licence.
