"""Checks the Fetch lyrics module, by being kWomo to it and lrclib.net too. Nothing here goes online. Run by ctest, with the script runner
made for tests: it asks the stand-in, and passes over the waiting."""
import http.server
import json
import os
import re
import subprocess
import sys
import tempfile
import threading
import urllib.parse

here = os.path.dirname(os.path.abspath(__file__))
module = os.path.join(here, "..", "modules", "fetch-lyrics")
runner = sys.argv[1:]
fails = 0
asked, agents = [], set()
trouble = []                                             # answers to give before the real one


def check(got, want, what):
    global fails
    if got != want:
        fails += 1
        print("FAIL", what, "\n  got ", got, "\n  want", want)


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        q = {k: v[0] for k, v in urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query).items()}
        asked.append(q)
        agents.add(self.headers["User-Agent"])
        name, code, head, body = q["track_name"], 200, {}, None
        if trouble:
            code, head, body = trouble.pop(0)
        elif name == "Timed":
            body = {"syncedLyrics": "[00:01.00]Olé", "plainLyrics": "Olé"}
        elif name == "Plain" and "album_name" not in q:
            body = {"syncedLyrics": None, "plainLyrics": "La\nla"}
        elif name == "Tune":
            body = {"instrumental": True, "syncedLyrics": None, "plainLyrics": None}
        elif name == "Garbled":
            body = "<html>"
        else:
            code, body = 404, {"code": 404}
        self.send_response(code)
        for k, v in head.items():
            self.send_header(k, v)
        self.end_headers()
        try:
            self.wfile.write((body if isinstance(body, str) else json.dumps(body)).encode())
        except OSError:
            pass                                         # it had heard enough

    def log_message(self, *a):
        pass


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
threading.Thread(target=server.serve_forever, daemon=True).start()
env = {**os.environ, "KWOMO_TEST_SITE": str(server.server_port), "KWOMO_TEST_QUICK": "1"}


def song(title, artist="Me", album="Mine", seconds=61.4, path="/none/x.mp3"):
    return {"path": path, "title": title, "artist": artist, "album": album, "seconds": seconds}


def go(folder, songs, page=2, change=None):
    """One round, with a kWomo that hands out short pages. What it waited, and what it showed."""
    asked.clear()
    own = os.path.join(folder, "fetch-lyrics")
    os.makedirs(own, exist_ok=True)
    p = subprocess.Popen([*runner, module, "fetch.lua", "--reaches", "lrclib.net"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)

    def say(*events):
        p.stdin.write(b"".join(json.dumps(e).encode() + b"\n" for e in events))
        p.stdin.flush()
    say({"event": "hello", "files": own, "kwomo": "1"})
    said, names = [], 0
    while not said or not re.match("Done|Nothing new|.*Stopped", said[-1][0]):
        e = json.loads(p.stdout.readline())
        if e["do"] == "show":
            said.append(e["lines"])
        if e["do"] == "list":
            if change and e["from"]:
                songs[:] = change.pop()
                names += 1
            say({"event": "track", "path": "/none", "title": "", "artist": "", "album": "", "seconds": 0},      # it didn't ask about this
                {"event": "list", "list": str(names), "from": e["from"], "of": len(songs), "songs": songs[e["from"]:e["from"] + page]})
    p.stdin.close()
    p.stdout.close()
    slept = [float(l.split()[1]) for l in p.stderr.read().decode().splitlines() if l.startswith("waited")]
    p.wait(5)
    return [s for s in slept if s], said


def read(*parts):
    with open(os.path.join(*parts), encoding="utf-8") as f:
        return f.read()


with tempfile.TemporaryDirectory() as d:
    own = os.path.join(d, "music.mp3")
    with open(os.path.join(d, "music.lrc"), "w") as f:
        f.write("[00:01.00]Mine")
    everything = [song("Timed"), song("Plain"), song("Tune"), song("Nobody"), song("Timed"), song("Has its own", path=own),
                  song("No artist", artist=""), song("No length", seconds=0), song("Too long", seconds=4000), song("Radio", path="http://x/y")]
    slept, said = go(d, everything)
    own = os.path.join(d, "fetch-lyrics")
    check(read(own, "words", "me", "mine", "timed.lrc"), "[00:01.00]Olé\n", "words with times")
    check(read(own, "words", "me", "mine", "plain.txt"), "La\nla\n", "words without, found by asking again without the album")
    check([q["track_name"] for q in asked], ["Timed", "Plain", "Plain", "Tune", "Nobody", "Nobody"], "asks once for each, and only what it must")
    check(asked[0], {"artist_name": "Me", "track_name": "Timed", "album_name": "Mine", "duration": "61"}, "sends that and nothing more")
    check(agents, {"kWomo/1 (https://github.com/utp-products/kwomo)"}, "says who it is")
    check(sum(slept) >= 5 * .69, True, "takes its time")
    check(said[-1][:3], ["Done.", "Found 2. No words for 2. 1 had their own.", "2 skipped: the files don't say who the artist is, or kWomo is still reading them."], "says how it went")
    check(sorted(os.listdir(own)), ["misses.txt", "words"], "leaves nothing else about")

    go(d, everything)
    check(asked, [], "doesn't ask twice")
    with open(os.path.join(own, "misses.txt"), "w") as f:
        f.write('[1,"none","me","mine","nobody"]\n[1,"instrumental","me","mine","tune"]\n[17')
    go(d, everything)
    check({q["track_name"] for q in asked}, {"Nobody"}, "asks again long after, but not about a tune with no words")

    trouble[:] = [(429, {"Retry-After": "7"}, "slow down"), (503, {}, "busy")]
    slept, said = go(d, [song("Timed", album="Later")])
    check(said[-1][1], "Found 1. No words for 0.", "carries on after being told to wait")
    check([s for s in slept if 6.9 <= s <= 9.2] != [], True, f"waits as long as it's told to: {slept}")
    trouble[:] = [(302, {"Location": "https://example.org/"}, "")]
    go(d, [song("Timed", album="Moved")])
    check(len(asked), 2, "doesn't follow the site anywhere else")
    slept, said = go(d, [song("Garbled"), song("Timed", album="After")])
    check((said[-1][1], len(asked)), ("Found 1. No words for 0.", 4), "gives up on one that keeps going wrong, for now")
    go(d, [song("Garbled")])
    check(len(asked), 3, "and tries it again next time")
    trouble[:] = [(200, {}, "x" * (5 << 20))]
    slept, said = go(d, [song("Timed", album="Flood")])
    check(said[-1][1], "Found 1. No words for 0.", "isn't drowned by a page that's far too long")

    trouble[:] = [(403, {}, "no")]
    check(go(d, [song("Timed", album="Refused")])[1][-1][0], "lrclib.net said no (403). Stopped.", "stops when it isn't welcome")
    go(d, [song("A1"), song("A2"), song("A3")], change=[[song("B1"), song("B2"), song("B3")]])
    check(sorted({q["track_name"] for q in asked}), ["B1", "B2", "B3"], "starts again if the list changes on the way")
    check(go(d, [])[1][-1][0], "Nothing new to look up.", "an empty list")
    go(d, [song("Str\u00c4SSE?", artist=" Bj\u00d6rk ", album="CON")])
    check(asked and read(own, "misses.txt").splitlines()[-1].split(",", 2)[2], '"björk","con","strässe?"]', "remembers names the way it always has")

print("fetch-lyrics:", "failed" if fails else "passed")
sys.exit(bool(fails))
