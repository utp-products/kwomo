"""Checks the Fetch lyrics module against a stand-in for lrclib.net. Nothing here goes online. Run by ctest."""
import http.server
import json
import os
import sys
import tempfile
import threading
import urllib.parse

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, "..", "modules", "fetch-lyrics"))
import fetch  # noqa: E402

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
        self.wfile.write((body if isinstance(body, str) else json.dumps(body)).encode())

    def log_message(self, *a):
        pass


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
threading.Thread(target=server.serve_forever, daemon=True).start()
fetch.SITE = f"http://127.0.0.1:{server.server_port}/api/get"
os.environ["no_proxy"] = "*"


def song(title, artist="Me", album="Mine", seconds=61.4, path="/none/x.mp3"):
    return {"path": path, "title": title, "artist": artist, "album": album, "seconds": seconds}


def go(folder, songs, page=2, change=None):
    """One round, with a kWomo that hands out short pages."""
    slept, said, names = [], [], []

    def tell(e):
        said.append(e)
        if e["do"] == "list":
            f.heard.put({"event": "track"})              # things it didn't ask about can come in between
            if change and e["from"]:
                songs[:] = change.pop()
                names.append(0)
            f.heard.put({"event": "list", "list": len(names), "from": e["from"], "of": len(songs), "songs": songs[e["from"]:e["from"] + page]})
    f = fetch.Fetcher(tell, slept.append)
    f.folder = folder
    f.agent = "kWomo/1 (x)"
    f.remember()
    asked.clear()
    unread = f.round()
    return f, unread, slept, [s["lines"] for s in said if s["do"] == "show"]


def read(*parts):
    with open(os.path.join(*parts), encoding="utf-8") as f:
        return f.read()


with tempfile.TemporaryDirectory() as d:
    own = os.path.join(d, "music.mp3")
    with open(os.path.join(d, "music.lrc"), "w") as f:
        f.write("[00:01.00]Mine")
    everything = [song("Timed"), song("Plain"), song("Tune"), song("Nobody"), song("Timed"), song("Has its own", path=own),
                  song("No artist", artist=""), song("No length", seconds=0), song("Too long", seconds=4000), song("Radio", path="http://x/y")]
    f, unread, slept, said = go(d, everything)
    check(read(d, "words", "me", "mine", "timed.lrc"), "[00:01.00]Olé\n", "words with times")
    check(read(d, "words", "me", "mine", "plain.txt"), "La\nla\n", "words without, found by asking again without the album")
    check((f.found, f.none, f.had, unread), (2, 2, 1, 2), "the count")
    check([q["track_name"] for q in asked], ["Timed", "Plain", "Plain", "Tune", "Nobody", "Nobody"], "asks once for each, and only what it must")
    check(asked[0], {"artist_name": "Me", "track_name": "Timed", "album_name": "Mine", "duration": "61"}, "sends that and nothing more")
    check(agents, {"kWomo/1 (x)"}, "says who it is")
    check(min(slept) >= fetch.REST and sum(slept) >= 5 * .6, True, "takes its time")
    check(said[-1][:2], ["Done.", "Found 2. No words for 2. 1 had their own."], "says how it went")
    check(sorted(os.listdir(d)), ["misses.txt", "music.lrc", "words"], "leaves nothing else about")

    go(d, everything)
    check(asked, [], "doesn't ask twice")
    with open(os.path.join(d, "misses.txt"), "w") as f:
        f.write('[1,"none","me","mine","nobody"]\n[1,"instrumental","me","mine","tune"]\n[17')
    go(d, everything)
    check({q["track_name"] for q in asked}, {"Nobody"}, "asks again long after, but not about a tune with no words")

    trouble[:] = [(429, {"Retry-After": "7"}, "slow down"), (503, {}, "busy")]
    f, _, slept, _ = go(d, [song("Timed", album="Later")])
    check(f.found == 1 and any(7 <= s <= 9.1 for s in slept), True, "waits when told to, then carries on")
    f, _, _, said = go(d, [song("Garbled"), song("Timed", album="After")])
    check((f.found, len(asked)), (1, 4), "gives up on one that keeps going wrong, for now")
    go(d, [song("Garbled")])
    check(len(asked), 3, "and tries it again next time")

    trouble[:] = [(403, {}, "no")]
    try:
        go(d, [song("Timed", album="Refused")])
        check("carried on", "stopped", "stops when it isn't welcome")
    except fetch.Refused:
        pass
    go(d, [song("A1"), song("A2"), song("A3")], change=[[song("B1"), song("B2"), song("B3")]])
    check(sorted({q["track_name"] for q in asked}), ["B1", "B2", "B3"], "starts again if the list changes on the way")
    check(go(d, [])[3][-1][0], "Nothing new to look up.", "an empty list")

print("fetch-lyrics:", "failed" if fails else "passed")
sys.exit(bool(fails))
