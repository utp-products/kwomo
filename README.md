<img alt="kWomo. Wake me if it skips." src="assets/kwomo-banner-readme.png" width="700">

# kWomo

A small, quick audio player. It plays files and playlists, adding no gap of its own between tracks, and everything else is a
module you add if you want it. You get as much or as little as you desire.

The smaller you make the window, the simpler it becomes: title and time when it's tiny, bitrate and meters when
there's room.

<img alt="kWomo playing a song in its boombox skin. The level lights and speakers move with the music." src="assets/kwomo-boombox-loop.gif" width="700">

kWomo runs on its own, on any Linux desktop, on FreeBSD and on Windows. It's also part of koWM, our window manager, and may pick up a few extras there, but
it will never need it.

**This is an early build (0.18.0).** It has its first four modules. [See what's coming](ROADMAP.md).

## Install

[What's supported](SUPPORT.md), system by system.

### Debian and Ubuntu

On Debian 13 or Ubuntu 26.04, download the `.deb` made for yours from the releases page. Then, in the folder it landed in:

```bash
sudo apt update
sudo apt install ./kwomo_0.18.0_debian13_amd64.deb
```

It brings SDL3 and FFmpeg along if you don't have them, and puts kWomo in your menu. To remove it: `sudo apt remove kwomo`.

### FreeBSD

On FreeBSD 15.2 (amd64), download the `.pkg` from the releases page. Then, in the folder it landed in:

```sh
sudo pkg install ./kwomo_0.18.0_freebsd15.2_amd64.pkg
```

It asks for SDL3, FFmpeg, libcurl and zenity, which draws the **Add** and **Save** windows. To remove it: `sudo pkg delete kwomo`.

### Windows

Download the file ending in `setup.exe` from the releases page and open it. Windows may warn you, because kWomo isn't signed. Choose **More info**, then
**Run anyway**. It installs only for you, so it doesn't need an administrator.

kWomo is then in the Start menu. To open a song with it from Explorer, right-click the song and choose **Open with**.

<img alt="kWomo on Windows 11, playing a song while it steps through its skins, with a longer stop on the VU needles." src="assets/kwomo-windows-skins.gif" width="662">

It plays MP3, FLAC, WAV, M4A and WMA. Ogg and Opus don't work on Windows yet. An N edition of Windows needs Microsoft's Media Feature Pack for M4A
and WMA.

To remove it, go to **Settings**, then **Apps**, then **Installed apps**. It keeps your settings unless you say otherwise.

To run it without installing, download the `windows_x64.zip` instead, unpack it, and open `kwomo.exe`. To remove that one, delete the folder.
Either way, your settings and last list are in `%AppData%\kwomo`.

## Build

You need CMake 3.16, a C and C++17 compiler, and SDL3. For M4A, Ogg, Opus and WMA you also need pkg-config and FFmpeg's
development files, and for Fetch lyrics, libcurl's. Leave out the second or third line below if you don't want those.

```bash
sudo apt install cmake g++ libsdl3-dev      # Debian 13 or newer, Ubuntu 25.04 or newer
sudo apt install pkg-config libavformat-dev libavcodec-dev libavutil-dev
sudo apt install libcurl4-openssl-dev
cmake -S . -B build && cmake --build build -j
./build/kwomo ~/Music
```

On FreeBSD, install these instead of the `apt` lines, then run the same two commands:

```sh
sudo pkg install cmake pkgconf sdl3 ffmpeg curl zenity
```

To put it in your menu, with its icon:

```bash
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=$HOME/.local
cmake --build build -j && cmake --install build
```

A copy in `~/.local` is the one that opens even if you install the package later. `which -a kwomo` lists every copy you have.

To build the Windows installer and zip, run `sh packaging/windows.sh` on Linux. The top of that file says what it needs.

To make a `.deb` of your own, install `dpkg-dev` as well and run `sh packaging/deb.sh`. It fits the Debian or Ubuntu release you
run it on.

`ctest --test-dir build` runs the tests. `./build/kwomo_tests ~/Music` also checks every track in a folder.

Used on Linux with Wayland, and tested with X11, on FreeBSD 15.2 and on Windows 11. It is written to run on the other BSDs and Haiku as
well, but nobody has tried it there yet, or on Windows 10 or macOS. [Want it on your system?](https://github.com/utp-products/kwomo/issues/new/choose)

## Modules

Press **M** to turn one on or off. FFmpeg is the exception: it's always on if it's there.

**Lyrics** shows the words, from a `.lrc` or `.txt` file beside the song or from inside an MP3 or FLAC. If they have times, it follows along,
and double-clicking a line takes you to it. It never goes online.

**Fetch lyrics** gets the words to your whole list from lrclib.net, for Lyrics to show. It sends only artist, title, album and length, and never
touches your music.

**Windows** plays M4A (AAC and Apple Lossless) and WMA with the decoders Windows already has. It comes with the Windows download.

**FFmpeg** plays M4A, Ogg, Opus, WMA and more, using the FFmpeg already on your computer. It is built along with kWomo if
FFmpeg's development files are there (see Build).

Rebuild it when your system moves to a new major version of FFmpeg. Until you do, kWomo says the module didn't load and
still plays MP3, FLAC and WAV. `kwomo --modules` lists what it found. To leave it out, build with `-DKWOMO_FFMPEG=OFF`.

A module can be a script in Lua, which is held to a short list of what it may do, or a program in any language, which can do anything a program
you run can do, so only add ones you trust. **[How to make one](modules/README.md)** has a complete one in six lines.

A module that handles sound loads into kWomo instead. To write one, start from `include/kwomo_module.h`. It is plain C, so any language that can build a shared library will do;
`tests/module.c` is a complete one in under 50 lines. A module goes in the `modules` folder beside the program, in
`lib/kwomo/modules` where kWomo is installed, or in `~/.local/share/kwomo/modules` (`%AppData%\kwomo\modules` on Windows). It runs inside kWomo, so only add ones you
trust.

## Skins

<a href="skins/README.md"><img src="skins/pictures/needles.png" width="32%" alt="kWomo with a pair of VU meters"> <img src="skins/pictures/cassette-deck.png" width="32%" alt="kWomo with a cassette deck"> <img src="skins/pictures/cd-player.png" width="32%" alt="kWomo as an early CD player"></a>

kWomo comes with twelve, seven of them with 70s and 80s audio gear in the display. **[See them all](skins/README.md)**, and how to make
your own. More, from us and from others, go on our [list of skins and modules](SKINS-AND-MODULES.md).

Right-click anywhere but a song and choose **Skins** to pick one; each is tried on as you move over it. **T** steps through them.

Real VU needles have weight, so they trail the music a little, and so do ours. In the Needles and Reel to reel skins, **Settings** in that menu can make them
land on the beat instead.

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
| Right-click anywhere but a song, then **About kWomo** | The version, with a button to copy it |
| Right-click anywhere but a song, then **Settings**, **Fading** | Fade when you skip (as it comes), between tracks too, or not at all |
| Right-click, Menu or Shift+F10 | Play, play next, remove, show in file manager, copy path |
| Ctrl+C | Copy the file path |
| + and - | Volume |
| F | Fold the playlist away |
| J or Ctrl+F | Find a song. Enter plays it, Escape goes back to the whole list |
| Ctrl+Z, Ctrl+Y | Undo and redo, up to 100 changes to the list |
| S | Shuffle |
| M | Turn modules on and off |
| T, Shift+T | Next skin, the one before |
| R | Repeat the list, then one track, then off |
| Ctrl+O | Open a playlist or files in place of this list |
| Ctrl+Shift+O | Add to this list instead |
| Ctrl+N | Clear the list |
| Ctrl+S, Ctrl+Q | Save the list, quit |
| Tab | Step through the buttons |
| F1 | Help. Also on the right-click menu |
| Ctrl+? or Ctrl+/ | Show these shortcuts in kWomo. Also on the right-click menu |

**One window.** Open a song or a list while kWomo is running and that window takes it: a song joins your list and plays, a list or folder
takes its place (Ctrl+Z goes back). `kwomo --new` opens a second window. On Wayland the window may only be marked as wanting you,
rather than coming to the front.

**Where your things are** (Linux and FreeBSD). Settings are in `~/.config/kwomo`, the last playlist in `~/.local/state/kwomo`, and
skins and modules in `~/.local/share/kwomo`. If you had kWomo before 0.18.0, the first two stay where they were until you move them:
right-click anywhere but a song, then **Settings**, then **Move settings to standard folders**. Or run `kwomo-move-files`.

**Default player.** kWomo asks once, and changes nothing unless you say yes. Change it later by right-clicking, then **Settings**, then
**Default player**, with songs and playlists apart. Stopping puts back what you had. If nothing else had claimed a kind of file, your
system may still pick kWomo for it: choose another player in your file manager to change that. On Windows, **Settings** opens the
page where Windows lets you choose.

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
| `src/Programs`, `src/Json` | Runs the modules that are programs, and talks to them |
| `src/script` | `kwomo-script`, which runs modules written in Lua and keeps them to what they asked for |
| `modules/ffmpeg` | The FFmpeg module |
| `modules/lyrics`, `modules/fetch-lyrics` | The lyrics modules |
| `src/Engine` | Reads ahead on its own thread and joins the tracks. Knows nothing about windows |
| `src/Tags` | Reads artist, title and album. Never writes to your music |
| `src/Playlist` | The list, and the files that hold one |
| `src/Find` | Searches the list |
| `src/Canvas` | Draws boxes, icons and text, sharp at any screen density |
| `src/App` | The window |
| `src/Skin` | Reads skins. The ones that come with kWomo are in `skins/` |

The sound card only ever takes from a five-second buffer, so a slow disk or network folder has time to recover. The tests
join two halves of a pure tone and fail if there is a click between them.

## Support kWomo

kWomo is free, and stays that way. If it earns its keep, you can [buy me a coffee](https://ko-fi.com/uncletallest) or [become a member](https://ko-fi.com/uncletallest/tiers).

## Credits

[SDL3](https://libsdl.org) (zlib licence), [dr_libs](https://github.com/mackron/dr_libs) and
[stb_truetype and stb_image](https://github.com/nothings/stb) (public domain), and the
[Atkinson Hyperlegible](https://github.com/googlefonts/atkinson-hyperlegible-next) fonts from the Braille Institute (Open Font
License, in `assets/OFL.txt`). [Lua](https://www.lua.org) runs the scripts (MIT, in `third_party/lua/LICENSE`), and
[libcurl](https://curl.se) fetches for them on Linux (curl licence). kWomo itself is MIT.
The FFmpeg module calls [FFmpeg](https://ffmpeg.org) (LGPL 2.1 or later, or GPL, depending on how yours was built) and contains none of it.

The name kWomo, its icon, its banner and Uncle Tallest's voice (`assets/sounds`) belong to Uncle Tallest Productions and are not covered by the MIT licence.
