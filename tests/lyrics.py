"""Checks the lyrics module. Run by ctest."""
import json
import os
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
module = os.path.join(here, "..", "modules", "lyrics")
sys.path.insert(0, module)
import lyrics  # noqa: E402

fails = 0


def check(got, want, what):
    global fails
    if got != want:
        fails += 1
        print("FAIL", what, "\n  got ", got, "\n  want", want)


def line(at, text):
    return {"at": at, "text": text}


check(lyrics.words("[ar:Me]\r\n[00:01.50]One\r\n[00:03][00:09.25]Twice\r\n[01:02:5]Last"),
      [line(1.5, "One"), line(3, "Twice"), line(9.25, "Twice"), line(62.5, "Last")], "times")
check(lyrics.words("[offset:+500]\n[00:01.00]One\n[00:00.20]Early"), [line(0, "Early"), line(.5, "One")], "offset, in order")
check(lyrics.words("[00:01.00]<00:01.00>One <00:01.50>two"), [line(1, "One two")], "a time for each word")
check(lyrics.words("[Chorus]\nLa\n\nLa la"), ["[Chorus]", "La", "", "La la"], "plain words")
check(lyrics.words("  \n\0"), [], "nothing")
check(lyrics.decode("é".encode("utf-8-sig")) + lyrics.decode("é".encode("utf-16")) + lyrics.decode(b"\xe9"), "ééé", "kinds of text")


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
    song = os.path.join(d, "a song.mp3")

    def put(name, data):
        with open(os.path.join(d, name), "wb") as f:
            f.write(data)

    other = b"\3engcomment\0not this"
    for version, text, want in (
            (4, b"\3eng\0" + "Olé\nTwo".encode(), ["Olé", "Two"]),
            (3, b"\1eng" + "\ufeff".encode("utf-16-le") + b"\0\0" + "\ufeffOlé".encode("utf-16-le"), ["Olé"]),
            (3, b"\1eng" + "\ufeffmine\0Olé".encode("utf-16-le"), ["Olé"]),
            (3, b"\1eng" + b"\xfe\xff\0\0" + "\ufeffOlé".encode("utf-16-be"), ["Olé"]),
            (2, b"\0eng\0[00:02.00]Ol\xe9", [line(2, "Olé")])):
        put("a song.mp3", tag(frame(b"COM" if version == 2 else b"COMM", other, version) + frame(b"ULT" if version == 2 else b"USLT", text, version), version))
        check(lyrics.inside(song), want, f"ID3 2.{version}")
    put("a song.mp3", tag(b"USLT\xff\xff\xff\x7f\0\0\3e", 4))
    check(lyrics.inside(song), [], "a broken tag")
    put("a.flac", flac("TITLE=x", "Lyrics=Ho\nhum"))
    check(lyrics.inside(os.path.join(d, "a.flac")), ["Ho", "hum"], "FLAC")
    put("b.flac", tag(b"", 4) + flac("UNSYNCEDLYRICS=[00:01.00]Ho"))
    check(lyrics.inside(os.path.join(d, "b.flac")), [line(1, "Ho")], "FLAC with an ID3 tag in front")
    whole = flac("LYRICS=Ho")
    for n in range(len(whole)):
        put("c.flac", whole[:n])
        lyrics.inside(os.path.join(d, "c.flac"))       # must not fall over
    put("a.lrc", "[00:01.00]Beside".encode())
    check(lyrics.beside(os.path.join(d, "a.flac")), [line(1, "Beside")], "a file beside the song")

    base = lyrics.kept(os.path.join(d, "fetch-lyrics"), "AC/DC", "", "Who?")
    check(os.path.relpath(base, d).split(os.sep), ["fetch-lyrics", "words", "ac_dc", "_", "who_"], "where fetched words are")
    for name in ("..", ".", "", "../../x", "CON", "nul.txt", "a" * 999, "\U0001f3b5" * 200, "x\udce9", "end. "):
        s = lyrics.safe(name)
        check(bool(s) and s not in (".", "..") and "/" not in s and len(s.encode()) < 200 and s not in ("con", "nul.txt"), True, "a safe name for " + repr(name)[:20])
    os.makedirs(os.path.dirname(base))
    told = [{"event": "hello", "files": os.path.join(d, "lyrics")},
            {"event": "track", "path": os.path.join(d, "none.mp3"), "title": "Who?", "artist": "AC/DC", "album": ""}, {"event": "time", "at": 1}]
    talk = subprocess.Popen([sys.executable, os.path.join(module, "lyrics.py")], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    for e in told[:2]:
        talk.stdin.write(json.dumps(e) + "\n")
    talk.stdin.flush()
    talk.stdout.readline()
    check(json.loads(talk.stdout.readline())["lines"][0], "No words for this one.", "none yet")
    with open(base + ".txt", "w") as f:
        f.write("Fetched")
    said = talk.communicate(json.dumps(told[2]) + "\n")[0]
    check(json.loads(said)["lines"], ["Fetched"], "shows them once they've been fetched")

    odd = os.path.join(os.fsencode(d), b"caf\xe9")
    try:
        with open(odd + b".lrc", "wb") as f:
            f.write(b"[00:01.00]Odd name")
        told = '{"event":"hello"}\n{"event":"track"}\n{"event":"track","path":"%s/caf\\udce9.mp3","title":"T","artist":"A"}\n' % d
        said = subprocess.run([sys.executable, os.path.join(module, "lyrics.py")], input=told, capture_output=True, text=True)
        check(said.stdout.split("\n")[1], '{"do": "show", "title": "A - T", "lines": [{"at": 1.0, "text": "Odd name"}]}', "the whole conversation " + said.stderr)
    except OSError:
        pass                                           # not every system allows that name

print("lyrics:", "failed" if fails else "passed")
sys.exit(bool(fails))
