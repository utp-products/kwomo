"""Lyrics for kWomo. The words come from a .lrc or .txt file beside the song, from inside the song itself, or from what
the Fetch lyrics module has saved.

It only looks on your own computer. It never goes online.
"""
import json
import os
import re
import sys

STAMP = re.compile(r"\[(\d+):(\d{1,2})(?:[.:](\d{1,3}))?\]")
WORD = re.compile(r"<\d+:\d{1,2}(?:[.:]\d{1,3})?>")   # a time for each word. Lines are enough for us
ABOUT = re.compile(r"\[[a-zA-Z#]+:.*\]$")              # [ar:Artist] and the like
MOST = 4 << 20


def words(text):
    """The lines to show: timed if the text has times in it, plain if not."""
    text = text.replace("\r\n", "\n").replace("\r", "\n").strip("\n\0 ")
    timed, plain = [], []
    offset = re.search(r"^\[offset:\s*([+-]?\d+)\s*\]", text, re.M | re.I)
    sooner = int(offset.group(1)) / 1000 if offset else 0
    for line in text.split("\n"):
        line = line.strip()
        at = []
        while m := STAMP.match(line):
            part = float("0." + m.group(3)) if m.group(3) else 0
            at.append(int(m.group(1)) * 60 + int(m.group(2)) + part)
            line = line[m.end():].lstrip()
        line = " ".join(WORD.sub(" ", line).split())
        if at:
            timed += [{"at": max(0, t - sooner), "text": line} for t in at]
        elif not ABOUT.match(line):
            plain.append(line)
    return sorted(timed, key=lambda l: l["at"]) or (plain if any(plain) else [])


def decode(raw):
    if raw[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return raw.decode("utf-16", "replace")
    try:
        return raw.decode("utf-8-sig")
    except UnicodeError:
        return raw.decode("cp1252", "replace")


def safe(name):
    """As a file or folder name on any system."""
    name = re.sub(r'[<>:"/\\|?*\x00-\x1f\ud800-\udfff]', "_", name.strip().casefold())
    name = name.encode()[:180].decode("utf-8", "ignore").rstrip(". ")
    if re.fullmatch(r"(con|prn|aux|nul|com\d|lpt\d)(\..*)?", name):
        name = "_" + name
    return name or "_"


def kept(folder, artist, album, title):
    """Where Fetch lyrics saves a song's words, less the ending. `folder` is its own."""
    return os.path.join(folder, "words", safe(artist), safe(album), safe(title))


def beside(path):
    return read(os.path.splitext(path)[0])


def read(base):
    for ending in (".lrc", ".LRC", ".txt"):
        try:
            with open(base + ending, "rb") as f:
                if found := words(decode(f.read(MOST))):
                    return found
        except OSError:
            pass
    return []


def seven(b):
    return b[0] << 21 | b[1] << 14 | b[2] << 7 | b[3]


def id3(f):
    """The words in an MP3's tag."""
    head = f.read(10)
    if len(head) < 10 or head[:3] != b"ID3" or not 2 <= head[3] <= 4:
        return []
    version, flags, size = head[3], head[5], seven(head[6:])
    end = 10 + size
    if version == 3 and flags & 0x40:
        f.seek(int.from_bytes(f.read(4), "big"), 1)
    elif version == 4 and flags & 0x40:
        f.seek(seven(f.read(4)) - 4, 1)
    short = version == 2
    while f.tell() + 10 < end:
        h = f.read(6 if short else 10)
        if len(h) < (6 if short else 10) or not h[0]:
            break
        name = h[:3] if short else h[:4]
        size = int.from_bytes(h[3:6], "big") if short else seven(h[4:8]) if version == 4 else int.from_bytes(h[4:8], "big")
        packed = not short and h[9] & (0x0C if version == 4 else 0xC0)
        if name not in (b"USLT", b"ULT") or packed or not 5 < size < MOST:
            f.seek(size, 1)
            continue
        d = f.read(size)
        if version == 4 and h[9] & 1:
            d = d[4:]
        if flags & 0x80 or (version == 4 and h[9] & 2):
            d = d.replace(b"\xff\x00", b"\xff")
        kind, d = d[0], d[4:]                          # after the language comes a description, then the words
        if kind in (1, 2):
            at = 0
            while d[at:at + 2] not in (b"\0\0", b""):
                at += 2
            text = d[at + 2:]
            if kind == 1 and text[:2] not in (b"\xff\xfe", b"\xfe\xff"):
                text = d[:2] + text                    # some only say once which way round it is
            text = text.decode("utf-16" if kind == 1 else "utf-16-be", "replace")
        else:
            text = decode(d.split(b"\0", 1)[-1])
        if found := words(text):
            return found
    return []


def flac(f):
    if f.read(4) != b"fLaC":
        return []
    while len(h := f.read(4)) == 4:
        size = int.from_bytes(h[1:], "big")
        if h[0] & 127 == 4:
            d, at, got = f.read(size), 0, {}

            def number():
                nonlocal at
                at += 4
                return int.from_bytes(d[at - 4:at], "little")
            n = number()                               # who made the file
            at += n
            for _ in range(min(number(), 100000)):
                n = number()
                if at + n > len(d):
                    break
                key, _, value = d[at:at + n].partition(b"=")
                got[key.upper()] = value
                at += n
            for key in (b"SYNCEDLYRICS", b"LYRICS", b"UNSYNCEDLYRICS", b"UNSYNCED LYRICS"):
                if found := words(got.get(key, b"").decode("utf-8", "replace")):
                    return found
            return []
        if h[0] & 128:
            break
        f.seek(size, 1)
    return []


def inside(path):
    try:
        with open(path, "rb") as f:
            if found := id3(f):
                return found
            f.seek(0)
            if (head := f.read(10))[:3] == b"ID3" and len(head) == 10:      # some FLACs have one of these in front
                f.seek(10 + seven(head[6:]) + (10 if head[5] & 0x10 else 0))
            else:
                f.seek(0)
            return flac(f)
    except (OSError, IndexError, ValueError):
        return []


def show(title, lines):
    print(json.dumps({"do": "show", "title": title, "lines": lines}), flush=True)


def main():
    on, missing, fetched = None, False, ""
    for line in sys.stdin:
        e = json.loads(line)
        if e["event"] == "hello":
            show("", ["Play something."])
            if e.get("files"):
                fetched = os.path.join(os.path.dirname(e["files"]), "fetch-lyrics")
        if e["event"] == "time" and missing and (found := read(base)):      # it has just been fetched
            missing = False
            show(title, found)
        if e["event"] != "track" or "path" not in e:
            continue
        title = " - ".join(x for x in (e["artist"], e["title"]) if x)
        if on == (e["path"], title):                   # the same song, told again
            continue
        on = (e["path"], title)
        name = os.path.splitext(os.path.basename(e["path"]))[0] + ".lrc"
        base = kept(fetched, e["artist"], e.get("album", ""), e["title"])
        found = beside(e["path"]) or inside(e["path"]) or (read(base) if fetched else [])
        missing = bool(fetched) and not found
        hint = ["beside the song, or turn on Fetch lyrics."] if e["artist"] else [
            "beside the song.", "", "Fetch lyrics can't look it up, because the file doesn't say who the artist is."]
        show(title, found or ["No words for this one.", "", "To add them, put a file called", name] + hint)


if __name__ == "__main__":
    try:
        main()
    except (KeyboardInterrupt, BrokenPipeError):
        pass
