"""Fetch lyrics for kWomo. Goes through the open list and gets the words from lrclib.net, for the Lyrics module to show.

It sends the artist, title, album and length of each song, and nothing else. It writes only in its own folder:
words/Artist/Album/Title.lrc (or .txt if the words have no times), and misses.txt, so it doesn't keep asking.
"""
import http.client
import json
import os
import queue
import random
import re
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

sys.dont_write_bytecode = True
sys.path.insert(1, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "lyrics"))
try:
    from lyrics import beside, inside, kept
except ImportError:
    sys.exit("Fetch lyrics needs the Lyrics module beside it")

SITE = "https://lrclib.net/api/get"
HOME = "https://github.com/utp-products/kwomo"
APART = 0.7              # seconds from one question to the next. LRCLIB allows about 90 a minute
REST = 0.3               # and at least this long after an answer
AGAIN = 90 * 86400       # ask again about a song it didn't have after this long
MOST = 4 << 20


class Refused(Exception):
    pass


class Fetcher:
    def __init__(self, tell, sleep=time.sleep):
        self.tell, self.sleep = tell, sleep
        self.heard = queue.Queue()
        self.agent = "kWomo (" + HOME + ")"
        self.folder = ""
        self.missed = {}
        self.last = self.shown = 0.0
        self.found = self.none = self.had = 0

    # What it remembers

    def remember(self):
        try:
            with open(os.path.join(self.folder, "misses.txt"), encoding="utf-8") as f:
                for line in f:
                    try:
                        when, why, *key = json.loads(line)
                        self.missed[tuple(key)] = (float(when), why)
                    except (ValueError, TypeError):
                        pass                             # the last line, if it was cut short
        except OSError:
            pass

    def miss(self, key, why):
        self.missed[key] = (time.time(), why)
        with open(os.path.join(self.folder, "misses.txt"), "a", encoding="utf-8") as f:
            f.write(json.dumps([int(time.time()), why, *key]) + "\n")

    def known_miss(self, key):
        when, why = self.missed.get(key, (0, ""))
        return why == "instrumental" or time.time() - when < AGAIN

    def keep(self, song, ending, text):
        to = kept(self.folder, song["artist"], song["album"], song["title"]) + ending
        os.makedirs(os.path.dirname(to), exist_ok=True)
        with open(to + ".part", "w", encoding="utf-8", newline="\n") as f:
            f.write(text.strip() + "\n")
        os.replace(to + ".part", to)

    # Asking

    def ask(self, **about):
        """What LRCLIB has, or None. Waits its turn, and as long as it's told to."""
        tries = 0
        wait = 5
        while True:
            self.sleep(max(0, REST, self.last + APART - time.monotonic()))
            self.last = time.monotonic()
            request = urllib.request.Request(SITE + "?" + urllib.parse.urlencode(about), headers={"User-Agent": self.agent})
            try:
                with urllib.request.urlopen(request, timeout=30) as r:
                    got = json.loads(r.read(MOST))
                    if isinstance(got, dict):
                        return got
                    raise ValueError
            except urllib.error.HTTPError as e:
                e.close()
                if e.code in (400, 404):
                    return None
                if e.code in (401, 403):
                    raise Refused(f"lrclib.net said no ({e.code})")
                if e.code == 429:
                    try:
                        hold = max(1, int(e.headers.get("Retry-After", "")))
                    except ValueError:
                        hold = 60
                    hold *= 1 + random.random() * .3
                    self.show([f"lrclib.net asked for a rest. Carrying on in {round(hold)} seconds."])
                    self.sleep(hold)
                    continue
                tries += 1                               # it's having trouble, perhaps only with this song
            except (ValueError, TimeoutError, http.client.HTTPException):
                tries += 1
            except OSError:
                self.show(["Can't reach lrclib.net. Trying again soon."])
            if tries >= 3:
                raise TimeoutError
            self.sleep(wait * (1 + random.random() * .3))
            wait = min(wait * 2, 300)

    def fetch(self, song, key):
        about = {"artist_name": song["artist"], "track_name": song["title"], "duration": round(song["seconds"])}
        got = self.ask(**about, album_name=song["album"]) if song["album"] else None
        got = got or self.ask(**about)                   # albums go by many names. The length still has to match
        got = got or {}
        timed, plain = got.get("syncedLyrics"), got.get("plainLyrics")
        if isinstance(timed, str) and timed.strip():
            self.keep(song, ".lrc", timed)
        elif isinstance(plain, str) and plain.strip():
            self.keep(song, ".txt", plain)
        else:
            self.miss(key, "instrumental" if got.get("instrumental") else "none")
            self.none += 1
            return
        self.found += 1

    # Going through the list

    def songs(self):
        """The open list, a page at a time, and from the top again if it changes on the way."""
        all_, start, same = [], 0, None
        while True:
            self.tell({"do": "list", "from": start})
            while (page := self.heard.get()).get("event") != "list" or page.get("from") != start:
                pass
            if start and page.get("list") != same:
                all_, start = [], 0
                self.sleep(1)
                continue
            same = page.get("list")
            all_ += page["songs"]
            start += len(page["songs"])
            if not page["songs"] or start >= page["of"]:
                return all_

    def round(self):
        """Once through. Says how many couldn't be looked up, for want of an artist or a length."""
        todo, unread = {}, 0
        for s in self.songs():
            if "://" in s["path"]:
                continue
            if not s["artist"] or not s["title"] or not s["seconds"]:
                unread += 1
                continue
            key = tuple(s[k].strip().casefold() for k in ("artist", "album", "title"))
            base = kept(self.folder, s["artist"], s["album"], s["title"])
            if not 1 <= round(s["seconds"]) <= 3600 or key in todo or self.known_miss(key):
                continue
            if not any(os.path.exists(base + e) for e in (".lrc", ".txt")):
                todo[key] = s
        self.found = self.none = self.had = 0
        began, asked = time.monotonic(), 0
        for n, (key, s) in enumerate(todo.items()):
            left = ""
            if asked >= 10:
                minutes = (time.monotonic() - began) / n * (len(todo) - n) / 60
                left = "About " + (f"{minutes / 60:.1f} hours" if minutes > 90 else f"{max(1, round(minutes))} min") + " to go."
            if time.monotonic() - self.shown > 1 or n == 0:
                self.show([f"{n + 1:,} of {len(todo):,}: {s['artist']} - {s['title']}", self.tally(), left])
            if beside(s["path"]) or inside(s["path"]):
                self.had += 1
                continue
            asked += 1
            try:
                self.fetch(s, key)
            except TimeoutError:
                pass                                     # next time
        done = ["Done." if todo else "Nothing new to look up.", self.tally() if todo else ""]
        if unread:
            done.append(f"{unread:,} skipped: the files don't say who the artist is, or kWomo is still reading them.")
        self.show(done)
        return unread

    def tally(self):
        return f"Found {self.found:,}. No words for {self.none:,}." + (f" {self.had:,} had their own." if self.had else "")

    def show(self, lines):
        self.shown = time.monotonic()
        self.tell({"do": "show", "title": "Fetch lyrics", "lines": lines + [
            "", "It sends lrclib.net only the artist, title, album and length.",
            "Close this window to stop. It carries on from there next time."]})

    def run(self):
        hello = self.heard.get()
        self.agent = f"kWomo/{hello.get('kwomo', '')} ({HOME})"
        self.folder = hello.get("files", "")
        if not self.folder:
            self.show(["It needs a newer kWomo."])
            return
        self.remember()
        before = None
        try:
            while True:
                unread = self.round()
                if unread and unread != before:          # kWomo is still reading them
                    before = unread
                    self.sleep(20)
                else:                                    # wait for another song, in case the list has changed
                    before = None
                    while not self.heard.empty():
                        self.heard.get()
                    while self.heard.get().get("event") != "track":
                        pass
        except Refused as e:
            self.show([str(e) + ". Stopped."])
        except OSError as e:
            self.show([f"Can't save: {e.strerror or e}. Stopped."])


def main():
    lock = threading.Lock()

    def tell(what):
        with lock:
            print(json.dumps(what), flush=True)
    f = Fetcher(tell)

    def work():
        try:
            f.run()
        except BrokenPipeError:
            os._exit(0)
    threading.Thread(target=work, daemon=True).start()
    for line in sys.stdin:
        e = json.loads(line)
        if e["event"] in ("hello", "list", "track"):
            f.heard.put(e)
    sys.stdout.flush()
    os._exit(0)                                          # a file being written is only a .part until it's whole


if __name__ == "__main__":
    try:
        main()
    except (KeyboardInterrupt, BrokenPipeError):
        pass
