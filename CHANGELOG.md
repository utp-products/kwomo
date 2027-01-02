# Changes

What's new in each version, newest first. A release's notes on GitHub come from here.

## 0.18.0

**New**

- **Help.** Press F1, or right-click anywhere but a song and choose **Help**, for the basics in plain words.
- **Keyboard shortcuts.** Press Ctrl+? (or Ctrl+/), or choose **Keyboard shortcuts** on the same menu, to see them all in a window.
- **Manual page.** `man kwomo` on Linux and FreeBSD.
- **XDG folders** on Linux and FreeBSD. Settings are now kept in `~/.config/kwomo` and the last playlist in `~/.local/state/kwomo`. If you had kWomo before, yours are used where they are until you move them: right-click anywhere but a song, then **Settings**, then **Move settings to standard folders**, or run `kwomo-move-files` (`-n` shows what it would do first). Skins and modules stay in `~/.local/share/kwomo`.

**Changed**

- `kwomo-script`, which kWomo runs for modules written in Lua, moved from `lib/kwomo` to `libexec/kwomo`, where Linux and FreeBSD both keep programs that other programs run.

## 0.17.0

**New**

- **FreeBSD.** There's now a package for FreeBSD 15.2 on amd64.

## 0.16.1

**Fixed**

- The question about opening songs and playlists with kWomo could close before anyone saw it, and then was never asked again. It now stays until you answer. If you haven't said yes yet, you'll be asked once more.
- With **Fade between tracks too**, very short tracks lost much of themselves. A fade now takes no more than a tenth of the track.
- A narrow window has no **Clear** button, so **Clear playlist** is now on the right-click menus too. Ctrl+Z puts the list back.

## 0.16.0

**New**

- **One window.** Opening a song or a list while kWomo is running hands it to that window, instead of starting a second one. A song joins your list and plays; a list or folder takes its place, and Ctrl+Z goes back. `kwomo --new` still opens a second window.
- **Default player.** On Linux, kWomo asks once whether to open songs and playlists, and changes nothing unless you say yes. **Settings**, then **Default player**, turns each on or off. On Windows, **Settings** opens the page where Windows lets you choose.
- **A shorter menu.** Right-click anywhere but a song for **About kWomo**, **Settings** and **Skins**. Fading, Uncle Tallest, modules and the needles are under Settings, and skins are under Skins.
- **Fading.** Skip, or pick another song, and the one playing fades away before the next begins. Right-click anywhere but a song and choose **Settings**, then **Fading**, to fade between tracks too, or not at all. A full cross-fade is planned at some point.
- **About kWomo.** Right-click anywhere but a song and choose it to see which version you have, with a button that copies the number for a bug report.

## 0.15.0

**New**

- **M4A and WMA on Windows,** including AAC and Apple Lossless. kWomo uses the decoders Windows already has, so there's nothing else to install. An M4A file that says where its sound starts and ends is trimmed to match, so the encoder's padding isn't heard between tracks. Silence that's part of the recording stays.

## 0.14.2

**New**

- **Needles on the beat.** VU needles trail the music, because real ones have weight. If you'd rather see them land on the beat, right-click anywhere but a song in the Needles or Reel to reel skin. They swing just the same, only sooner.

## 0.14.1

**New**

- **A Windows installer.** It puts kWomo in the Start menu and under **Open with** for music and playlists, and it never needs an administrator. The zip is still there if you'd rather not install anything. If you have the zip already, your settings carry over, and you can delete the old folder.

**Changed**

- The Cassette deck's lights turn orange a little later, in line with the other skins.

## 0.14.0

**New**

- **Windows,** in a basic version that plays MP3, FLAC and WAV. We've tried it on Windows 11. Nobody has tried Windows 10. It's a zip: unpack it and open `kwomo.exe`. An installer comes next. [How to install it](https://github.com/utp-products/kwomo#windows).
- **Modules can be scripts,** written in Lua, and need nothing installed to run them. A script is held to a short list: the player's controls, the songs in your list and files of the same name beside them, a folder to save in, and the sites it names. kWomo can't check what it sends to those sites. [How to write one](https://github.com/utp-products/kwomo/blob/main/modules/README.md#a-script).

**Changed**

- Lyrics and Fetch lyrics are scripts now, so they no longer need Python. They work as before, and words you've already fetched are still there.
- Jumping around in a song no longer opens the file again each time, which was slow over a network, most of all for MP3s.
- The meters suit modern recordings, which are far louder than old ones. The needles no longer sit in the red, and the bars show how loud the music sounds, where they used to show its highest peaks and stay near the top. For quieter records, a skin can set where the red starts: `zero vu`, in [Make your own](https://github.com/utp-products/kwomo/tree/main/skins#make-your-own).
- The small lamp on the needle meters lights only when the recording itself is clipped.

## 0.13.0

**New**

- **Uncle Tallest.** He has something to say the first time you open kWomo, and now and then after that. Right-click anywhere but a song and choose **Uncle Tallest...** to wake him, or to set how often he speaks up by himself, down to never. Music waits for him and carries on where it was. What he says may change.

**Changed**

- Menus can stick out of the window, so folding kWomo no longer hides most of them. If one is still too long for the screen, arrows and a bar show there's more.

## 0.12.0

**New**

- **Fetch lyrics**, a module that goes through your whole list and gets the words from [lrclib.net](https://lrclib.net), for Lyrics to show. It sends only the artist, title, album and length, and never touches your music. Off until you turn it on.
- Before you first turn on a module that goes online, kWomo shows what it says it sends, and where.
- For modules of your own: a folder to keep files in, and a way to ask for the open list.

**Changed**

- In Lyrics, double-click a line to go to it, the way you play a song in the list. A stray click no longer moves the song.

**Fixed**

- The click that brings one of kWomo's windows to the front now counts. It used to be ignored.

## 0.11.0

**New**

- **Modules can be written in any language.** kWomo tells a module what's playing and does what it asks, a line of JSON at a time. If one crashes, the music carries on. [How to make one](https://github.com/utp-products/kwomo/tree/main/modules).
- **Lyrics**, the first of them. It shows the words from a `.lrc` or `.txt` file beside the song, or from inside an MP3 or FLAC. If they have times, it follows along, and clicking a line takes you to it. It needs Python, and never goes online.
- Press **M** to turn modules on and off. They're all off to begin with.

**Changed**

- "Make your own..." from one of the plain skins now gives you a file that mentions gear, so you can see it's there to use.

## 0.10.0

**New**

- **CD player:** big blue-green digits and a grid of track numbers. A number goes dark once its track has played, and pressing one plays it.
- **Pocket player:** a little gray screen with black digits, marching arrows and a bar for how far you've got.
- [A page with a picture of every skin](https://github.com/utp-products/kwomo/tree/main/skins), and how to make and share your own.
- For skins of your own: `gear = cd` and `gear = pocket`.

## 0.9.0

**New**

- **Reel to reel:** ten-inch reels, a tape path and a pair of VU meters.
- **Boombox:** green, yellow and red lights, a tape door, and speakers that jump a little with the music.
- For skins of your own: `gear = reels` and `gear = boombox`.

## 0.8.0

**New**

- **Three skins with gear in the display:**
  - **Needles:** a pair of VU meters that swing the way real ones do.
  - **Tuner dial:** the pointer is your place in the song. Drag it to tune to another part.
  - **Cassette deck:** the tape winds from one reel to the other as you listen.
- A skin of your own can use any of them: `gear = needles`, `tuner`, `cassette` or `bars`.

**Fixed**

- The level lights go out when you pause, instead of stopping partway down.

## 0.7.0

**New**

- **Skins.** Five to begin with: Receiver, Teal, Silver, Gunmetal and Amber. Right-click anywhere but a song and move down the menu
  to try each one on, or press T.
- **Make your own** from that menu: a short text file of colors, which you can edit with kWomo open to see it change.
- **Pick several songs:** Shift+click, Ctrl+click, Shift with the arrow keys, or Ctrl+A. Then drag, move or remove them all at
  once. Find something and press Ctrl+A to pick everything it found.
- **Undo goes back up to 100 steps** and covers adding and moving as well as removing. Ctrl+Y does it again.
- **Right-click menu:** Play, Play next, Remove, Show in file manager, Copy file path.
- **Play next** slips songs in after the current one, then carries on from where it was. Your list stays in its own order.
- The window opens where you left it, on desktops that let it. Wayland doesn't.

**Fixed**

- With some window managers and newer versions of SDL, one click could count as two.

## 0.5.1

**Fixed**

- FLAC files with an ID3 tag on the front could start minutes in. They now start at the beginning. The files themselves were
  always fine.
- No more stray PipeWire messages in the terminal on computers where PipeWire isn't running.

**New**

- You can drag the scrollbar.

## 0.5.0

**New**

- **Shuffle:** press S, or the button beside the volume. The list you see stays in its own order.
- **Repeat:** R steps through the whole list, one track, and off.
- **Clear:** empties the list (Ctrl+N).
- **Open:** a playlist, files or both, in place of the current list (Ctrl+O).

Ctrl+Z takes back a Clear or an Open. In a narrow window some buttons hide, but the keys still work.

**Changed**

- Add is now Ctrl+Shift+O.

**Fixed**

- A playlist or folder opened from the command line or a file manager is now remembered as the last list. A single song isn't,
  so opening one can't wipe out the list you had.

## 0.4.0

The first public build. It plays MP3, FLAC and WAV by itself, and M4A, Ogg, Opus, WMA and more through FFmpeg, with no gap
between tracks. It reads and saves playlists, searches them as you type, and clears songs listed twice in a row.
