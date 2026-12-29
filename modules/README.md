# Modules

kWomo plays music by itself. A module adds something, and only if you want it. There are two kinds:

- **Sound modules** load into kWomo, because they handle the sound itself. FFmpeg is one. They're written against
  [`kwomo_module.h`](../include/kwomo_module.h).
- **Everything else runs on its own**, beside kWomo. If it crashes, the music carries on. It can be a [script in Lua](#a-script) or a
  [program in any language](#a-program). The rest of this page is about these.

Press **M**, or right-click anywhere but a song and choose **Settings**, then **Modules**, to turn one on or off. None is on until you say so, and
kWomo remembers which you chose. Closing a module's window turns it off.

**A script is held to a short list.** It can use the player's controls, read the songs in your list and files of the same name beside them, save in a
folder of its own, and reach only the sites its `module.txt` names. It can read another module's saved files only if `module.txt` says so. kWomo
can't check what it sends to those sites.

**A program can do anything a program you run can do,** so only add ones you trust.

We haven't vetted a module unless it comes with kWomo. That includes any you find in a pull request, an issue, or under Not vetted in our
[list](../SKINS-AND-MODULES.md).

## Lyrics

Shows the words to what's playing. If they have times, it follows along, and double-clicking a line takes you to it.

It looks for a `.lrc` or `.txt` file with the same name as the song, beside it, then for words inside an MP3 or FLAC, then for
what Fetch lyrics has saved. It only looks on your own computer.

## Fetch lyrics

Goes through your whole list and gets the words from [lrclib.net](https://lrclib.net), for Lyrics to show. It goes at the pace that site asks
for, so a thousand songs take ten minutes or more. Close its window to stop; it carries on from there next time. If you leave it on, it
starts with kWomo and looks up only what's new.

It sends the artist, title, album and length of each song, and nothing else. Songs that have words of their own are passed over. What it
finds goes in its own folder, never among your music.

## Make your own

Made one? [Tell us about it](https://github.com/utp-products/kwomo/issues/new?template=4-a-module.yml).

A module is a folder with a `module.txt` in it:

```
name = Hello
about = Says what's playing
run = hello.lua
```

If it goes online, say so with two more lines. kWomo shows them before the module is first turned on, and again if they change:

```
sends = the title of each song
reaches = example.org
```

Put the folder in `~/.local/share/kwomo/modules`, or on Windows in `%AppData%\kwomo\modules`.

## A script

If `run` names a `.lua` file, kWomo runs it itself, and whoever uses it needs nothing else. This is all of `hello.lua`:

```lua
while true do
    local event = kwomo.next()
    if event.event == "track" and event.title then
        kwomo.show("", {event.title, "by " .. event.artist})
    end
end
```

It's [Lua 5.5](https://www.lua.org/manual/5.5/), with its `string`, `table`, `math`, `utf8` and `coroutine`. There's no `io`, `os`, `debug` or `load`.
Instead there's this:

| Call | Does |
|---|---|
| `kwomo.next(seconds)` | Waits for the next [event](#what-kwomo-tells-you) and returns it as a table, or `nil` after that long. Without a number it waits as long as it takes. When kWomo is done with the script, this is where it ends |
| `kwomo.show(title, lines)`, `hide()`, `say(text)` | A window of the module's own, and a short message in kWomo's |
| `play()`, `pause()`, `skip()`, `back()`, `seek(at)`, `volume(to)` | What the buttons do |
| `list(from)` | Asks for the open list. It comes as an event |
| `read(path, from, count)` | Part of a song you've been told about, or of a file with the same name beside it. `nil` if it isn't there. Up to 16 MB at a time, and 4 MB if you don't say |
| `save(name, text)`, `append(name, text)` | Writes in the module's own folder. True if it worked. The name can have folders in it |
| `load(name)`, `has(name)` | Reads what you saved, and says whether it's there. With a module's name after it, reads what that one saved. That needs `reads = its-folder` in `module.txt` |
| `get(address, {name = value})` | Fetches an `https` page from a site under `reaches`. Returns the status, the page, and how many seconds the site asked you to wait, or `nil` and what went wrong. It doesn't follow redirects |
| `json(text)`, `encode(value)` | From JSON and to it. `nil` if it isn't JSON |
| `text(bytes)` | Any usual kind of text as UTF-8. Add `"utf-16le"` or `"utf-16be"` if you know |
| `trim(text)`, `fold(text)`, `safe(name)` | Without the spaces around it; in small letters, in any alphabet; as a file name that works anywhere |
| `clock()`, `time()` | Seconds that only go forward, and seconds since 1970 |

They're all in `kwomo`. `require "other"` runs `other.lua` from the module's folder, and `require "lyrics:words"` runs `words.lua` from the
module beside it called `lyrics`. `print` goes to the terminal kWomo was started from, and so do errors.

A script gets 64 MB of memory. One that runs for ten seconds without calling anything in `kwomo` is taken to be stuck, and stopped.

On Linux the system holds it to its folder and its sites as well, in case someone finds a hole in ours. That needs Linux 6.7 or newer; from 5.13 it covers
only the folder.

## A program

For anything a script can't do. `run` is the command, such as `python3 hello.py`. If it starts with a file in the folder, that's what runs. There's
no shell, so quotes and `$` mean nothing special. The program starts in its own folder.

Anything it saves belongs in the folder kWomo gives it (`files`, below), not beside the program, so that replacing the module loses nothing. You may
read another module's files, but only write your own.

This is all of `hello.py`:

```python
import json, sys

for line in sys.stdin:
    event = json.loads(line)
    if event["event"] == "track" and "title" in event:
        print(json.dumps({"do": "show", "lines": [event["title"], "by " + event["artist"]]}), flush=True)
```

kWomo writes to the program's input and reads its output, one line of JSON at a time. Send each line as soon as it's ready (that's
what `flush=True` does). When the input ends, finish up: kWomo gives you a little under half a second.

## What kWomo tells you

| Event | When | With it |
|---|---|---|
| `hello` | First, once | `kwomo`, its version. `api`, which is 1. `can`, the newer things it does (`list`). `files`, a folder for what you save |
| `list` | You asked for it | `from`, `of` (how many there are in all), and `songs`, each with what `track` has. Up to 500 at a time. `list` is the same on every page unless the list has changed in between: then start again |
| `track` | Another track is on, or more is known about this one | `path`, `title`, `artist`, `album`, `seconds` (0 if it isn't known yet) |
| `playing`, `paused` | It starts or pauses | `at`, in seconds |
| `stopped` | Nothing is on | |
| `time` | Each second while it plays, and after a jump | `at`, in seconds |

Any of these but `hello` can come twice, so don't count them. Pass over events you don't know: there will be more.

## What a program can ask for

| Ask | Does |
|---|---|
| `{"do": "show", "title": "...", "lines": [...]}` | Shows lines in a window of the module's own, in the colors of the skin. The title is optional |
| `{"do": "hide"}` | Closes that window |
| `{"do": "say", "text": "..."}` | Shows a short message in kWomo's window |
| `{"do": "play"}`, `pause`, `next`, `previous` | What the buttons do |
| `{"do": "list", "from": 0}` | Sends you the open list, starting there. Ask for the next part when one arrives |
| `{"do": "seek", "at": 61.5}` | Goes to that second |
| `{"do": "volume", "to": 0.5}` | 0 to 1 |

A line can be plain text, or `{"at": 12.5, "text": "..."}`. Lines with times light up when the song gets there, scroll by themselves, and can be
double-clicked. You don't have to keep time yourself.

Anything else you print goes to the terminal kWomo was started from, and so do errors. `kwomo --modules` lists what it found.

A file name that isn't UTF-8 has its odd bytes written as `\udc80` to `\udcff`. In Python, `os.fsencode(path)` gives you the real name.
