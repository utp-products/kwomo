"""Checks the Lyrics module, by being kWomo to it. Run by ctest, with the script runner to use."""
import json
import os
import struct
import subprocess
import sys
import tempfile

here = os.path.dirname(os.path.abspath(__file__))
module = os.path.join(here, "..", "modules", "lyrics")
runner = sys.argv[1:]
fails = checks = 0


def check(got, want, what):
    global fails, checks
    checks += 1
    if got != want:
        fails += 1
        print("FAIL", what, "\n  got ", got, "\n  want", want)


def line(at, text):
    return {"at": at, "text": text}


class Talk:
    def __init__(self, folder):
        self.p = subprocess.Popen([*runner, module, "lyrics.lua", "--reads", "fetch-lyrics"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.say({"event": "hello", "files": os.path.join(folder, "lyrics"), "kwomo": "0"})
        self.hear()
        self.n = 0

    def say(self, e):
        self.p.stdin.write(json.dumps(e).encode() + b"\n")
        self.p.stdin.flush()

    def hear(self):
        return json.loads(self.p.stdout.readline())

    def lines(self, path, **more):
        self.n += 1                              # another title each time, or it's the same song told again
        self.say({"event": "track", "path": path, "title": str(self.n), "artist": "", "album": "", **more})
        got = self.hear()["lines"]
        return [] if got[:1] == ["No words for this one."] else got


def frame(name, data, version):
    n = len(data)
    size = bytes((n >> 21 & 127, n >> 14 & 127, n >> 7 & 127, n & 127)) if version == 4 else struct.pack(">I", n)
    return name + (struct.pack(">I", n)[1:] if version == 2 else size + b"\0\0") + data


def tag(frames, version):
    n = len(frames) + 50
    return b"ID3" + bytes((version, 0, 0, 0, n >> 14 & 127, n >> 7 & 127, n & 127)) + frames + b"\0" * 50


def flac(*comments):
    c = [x.encode() for x in comments]
    d = struct.pack("<I", 3) + b"kWo" + struct.pack("<I", len(c)) + b"".join(struct.pack("<I", len(x)) + x for x in c)
    return b"fLaC\0\0\0\x22" + b"\0" * 34 + b"\x84" + struct.pack(">I", len(d))[1:] + d


with tempfile.TemporaryDirectory() as d:
    d = os.path.realpath(d)
    os.makedirs(os.path.join(d, "lyrics"))

    def put(name, data):
        with open(os.path.join(d, name), "wb") as f:
            f.write(data)
        return os.path.join(d, name)

    talk = Talk(d)

    def beside(data):
        put("w.lrc", data)
        return talk.lines(os.path.join(d, "w.mp3"))

    check(beside(b"[ar:Me]\r\n[00:01.50]One\r\n[00:03][00:09.25]Twice\r\n[01:02:5]Last"),
          [line(1.5, "One"), line(3, "Twice"), line(9.25, "Twice"), line(62.5, "Last")], "times")
    check(beside(b"[offset:+500]\n[00:01.00]One\n[00:00.20]Early"), [line(0, "Early"), line(.5, "One")], "offset, in order")
    check(beside(b"[00:01.00]<00:01.00>One <00:01.50>two"), [line(1, "One two")], "a time for each word")
    check(beside(b"[Chorus]\nLa\n\nLa la"), ["[Chorus]", "La", "", "La la"], "plain words")
    check(beside(b"  \n\0"), [], "nothing")
    for raw in ("é".encode("utf-8-sig"), "é".encode("utf-16"), b"\xfe\xff" + "é".encode("utf-16-be"), b"\xe9", "é".encode()):
        check(beside(raw), ["é"], "kinds of text " + repr(raw))

    other = b"\3engcomment\0not this"
    for version, text, want in (
            (4, b"\3eng\0" + "Olé\nTwo".encode(), ["Olé", "Two"]),
            (3, b"\1eng" + "\ufeff".encode("utf-16-le") + b"\0\0" + "\ufeffOlé".encode("utf-16-le"), ["Olé"]),
            (3, b"\1eng" + "\ufeffmine\0Olé".encode("utf-16-le"), ["Olé"]),
            (3, b"\1eng" + b"\xfe\xff\0\0" + "\ufeffOlé".encode("utf-16-be"), ["Olé"]),
            (4, b"\2eng\0\0" + "Olé".encode("utf-16-be"), ["Olé"]),
            (2, b"\0eng\0[00:02.00]Ol\xe9", [line(2, "Olé")])):
        song = put("a song.mp3", tag(frame(b"COM" if version == 2 else b"COMM", other, version) + frame(b"ULT" if version == 2 else b"USLT", text, version), version))
        check(talk.lines(song), want, f"ID3 2.{version}")
    put("a song.mp3", tag(b"USLT\xff\xff\xff\x7f\0\0\3e", 4))
    check(talk.lines(song), [], "a broken tag")
    whole = tag(frame(b"USLT", b"\1eng" + "\ufeffmine\0Olé".encode("utf-16-le"), 3), 3)
    for n in range(len(whole)):
        talk.lines(put("cut.mp3", whole[:n]))    # must not fall over
    check(talk.lines(put("a.flac", flac("TITLE=x", "Lyrics=Ho\nhum"))), ["Ho", "hum"], "FLAC")
    check(talk.lines(put("b.flac", tag(b"", 4) + flac("UNSYNCEDLYRICS=[00:01.00]Ho"))), [line(1, "Ho")], "FLAC with an ID3 tag in front")
    whole = flac("LYRICS=Ho")
    for n in range(len(whole)):
        talk.lines(put("c.flac", whole[:n]))
    put("a.lrc", b"[00:01.00]Beside")
    check(talk.lines(os.path.join(d, "a.flac")), [line(1, "Beside")], "a file beside the song comes first")

    kept = os.path.join(d, "fetch-lyrics", "words", "ac_dc", "_")
    os.makedirs(kept)
    check(talk.lines(os.path.join(d, "none.mp3"), title="Who?", artist="AC/DC"), [], "none yet")
    with open(os.path.join(kept, "who_.txt"), "w") as f:
        f.write("Fetched")
    talk.say({"event": "time", "at": 1})
    check(talk.hear(), {"do": "show", "title": "AC/DC - Who?", "lines": ["Fetched"]}, "shows them once they've been fetched")

    odd = os.path.join(os.fsencode(d), b"caf\xe9")
    try:
        if sys.platform == "win32" or any(r.endswith(".exe") for r in runner):
            raise OSError
        with open(odd + b".lrc", "wb") as f:
            f.write(b"[00:01.00]Odd name")
        check(talk.lines(d + "/caf\udce9.mp3"), [line(1, "Odd name")], "a file name that isn't UTF-8")
    except OSError:
        pass                                     # not every system allows that name
    check(talk.p.poll(), None, "still going")
    talk.p.stdin.close()
    check(talk.p.wait(5), 0, "stops when it's told to")

print("lyrics:", f"{fails} failed" if fails else f"passed all {checks}")
sys.exit(bool(fails))
