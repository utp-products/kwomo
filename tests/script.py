"""Checks what a script can't do. Run by ctest, with the two script runners: the real one, and the one that asks a stand-in for the internet."""
import json
import os
import subprocess
import sys
import tempfile

runner, tester = sys.argv[1], sys.argv[2]
before = sys.argv[3:]                            # what to start them with, such as Wine
fails = 0


def check(good, what, more=""):
    global fails
    if not good:
        fails += 1
        print("FAIL", what, more)


with tempfile.TemporaryDirectory() as d:
    d = os.path.realpath(d)
    for f in ("mods/bad", "mods/good", "saved/bad", "saved/good", "music", "private"):
        os.makedirs(os.path.join(d, f))
    song = os.path.join(d, "music", "song.mp3")
    secret = os.path.join(d, "private", "diary.txt")
    for path, text in ((song, "0123456789"), (os.path.join(d, "music", "song.lrc"), "words"), (os.path.join(d, "music", "other.txt"), "other"),
                       (secret, "Dear diary"), (os.path.join(d, "saved/good/theirs.txt"), "theirs"), (os.path.join(d, "mods/good/lib.lua"), "return {n = 7}")):
        with open(path, "w") as f:
            f.write(text)

    def run(script, *args, wait=20, exe=None, binary=None):
        """What it said it got: the script ends with say(...)."""
        with open(os.path.join(d, "mods/bad/bad.lua"), "wb") as f:
            f.write(binary or ("local hello = kwomo.next() local e = kwomo.next() local song = e.path "
                               "local function try(f, ...) local ok, a = pcall(f, ...) return ok and tostring(a) or 'NO: ' .. tostring(a) end\n" + script).encode())
        events = [{"event": "hello", "files": os.path.join(d, "saved", "bad"), "kwomo": "1"},
                  {"event": "track", "path": song, "title": "", "artist": "", "album": "", "seconds": 1}]
        p = subprocess.Popen([*before, exe or runner, os.path.join(d, "mods", "bad"), "bad.lua", *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        p.stdin.write(b"".join(json.dumps(e).encode() + b"\n" for e in events))
        p.stdin.flush()
        try:
            out = p.stdout.readline()
            p.stdin.close()
            code = p.wait(wait)
        except subprocess.TimeoutExpired:
            p.kill()
            return "TOO LONG", -1
        return (json.loads(out)["text"] if out else ""), code

    def says(script, want, what, *args, **more):
        got, _ = run("kwomo.say(tostring(" + script + "))", *args, **more)
        check(want in got, what, f"\n  got  {got}\n  want {want}")

    # What it may
    says("kwomo.read(song, 2, 3)", "234", "reads the song it was told about")
    says("kwomo.read((song:gsub('mp3$', 'lrc')))", "words", "and a file of the same name beside it")
    says("tostring(kwomo.save('a/b.txt', 'x')) .. kwomo.load('a/b.txt')", "truex", "saves in its own folder")
    says("kwomo.load('theirs.txt', 'good')", "theirs", "reads what another module saved, if module.txt says so", "--reads", "good")
    says("require('good:lib').n + require('good:lib').n", "14", "uses another module's file")

    # What it may not
    no = "NO: "
    path = json.dumps(secret)
    says(f"try(kwomo.read, {path})", no, "can't read any other file")
    says("try(kwomo.read, (song:gsub('song.mp3', 'other.txt')))", no, "nor another in the same folder")
    says("try(kwomo.read, (song:gsub('mp3$', '/../../private/diary.txt')))", no, "nor by going round")
    says("try(kwomo.read, (song:gsub('song.mp3', 'song/../../private/diary.txt')))", no, "nor round the other way")
    says("try(kwomo.read, song .. '\\0.txt')", no, "nor with a name that ends early")
    for name in ("../good/theirs.txt", "/etc/passwd", "a/../../x", "..", ".", "a//b", "C:x", "a\\\\b", "x.", "x ", "", "a/"):
        says(f"try(kwomo.save, '{name}', 'x') .. try(kwomo.load, '{name}')", no, f"can't save as {name!r}")
    says("try(kwomo.load, 'theirs.txt', 'good')", no, "can't read what another module saved, unless module.txt says so")
    says("try(kwomo.load, 'theirs.txt', '../saved/good')", no, "nor by another name for it", "--reads", "../saved/good")
    says("try(kwomo.get, 'https://example.org/')", no, "can't go online", exe=tester)
    for a in ("https://example.org/", "http://lrclib.net/", "https://lrclib.net:81/", "https://lrclib.net@example.org/", "https://lrclib.net.example.org/", "https://LRCLIB.net/",
              "https://lrclib.net", "file:///etc/passwd", "https://lrclib.net/ HTTP/1.1\\r\\nX: y", "https://lrclib.net/#@example.org/"):
        says(f"try(kwomo.get, '{a}')", no, f"can't reach {a}, only the site it named", "--reaches", "lrclib.net", exe=tester)
    names = "{" + ",".join(f"'{n}'" for n in ("io", "os", "debug", "package", "load", "loadfile", "dofile", "loadstring", "collectgarbage")) + "}"
    says(f"(function() local s = '' for _, n in ipairs({names}) do if _G[n] then s = s .. n end end return s .. tostring(string.dump) end)()", "nil", "has none of Lua's ways out")
    got, _ = run("kwomo.say(select(2, pcall(function() return _G.io or _G.os or _G.debug or _G.package or _G.load end)) == nil and 'none' or 'some')")
    check(got == "none", "none at all", got)
    for name in ("good:../../private/x", "../good/lib", "good:lib/x", "good/lib", ":lib", "good:"):
        says(f"try(require, '{name}')", no, f"can't load {name}")
    got, code = run("", binary=b"\x1bLua" + b"\x55\0\x19\x93\r\n\x1a\n" + b"\0" * 40)
    check("binary" in got and code == 1, "won't run compiled Lua, which can't be checked", got)

    # The second wall: what the system stops, had a script broken out of Lua altogether. Only the runner for tests can pretend to.
    def escape(what, where, *args):
        return run(f"kwomo.say(tostring(kwomo.escape('{what}', {json.dumps(where)})))", *args, exe=tester)[0]
    if sys.platform == "linux" and not before and os.path.exists("/usr/include/linux/landlock.h"):
        inside = os.path.join(d, "saved", "bad", "new.txt")
        if escape("write", os.path.join(d, "music", "x")) == "true" and not run("kwomo.say(tostring(kwomo.escape('fenced', '')))", exe=tester)[0] == "true":
            print("(this system has no fence to test)")
        else:
            check(escape("write", inside) == "true", "it can still write where it should")
            check(escape("write", os.path.join(d, "music", "y")) == "false", "it can't write anywhere else")
            check(escape("write", song) == "false" and os.path.getsize(song) == 10, "or over your music")
            check(escape("delete", song) == "false" and os.path.exists(song), "or delete it")
            check(escape("run", "/bin/true") == "false", "or start a program")
    elif sys.platform == "win32":                # Wine lets it
        check(escape("run", "cmd.exe /c exit 0") == "false", "it can't start a program")

    # Going wrong
    got, code = run("local t = {} for i = 1, 1e9 do t[i] = ('x'):rep(1000) .. i end")
    check("not enough memory" in got and code == 1, "gets so much memory and no more", got)
    says("try(string.rep, 'x', 1 << 40)", no, "nor all at once")
    got, code = run("local function f() return f() + 1 end f()")
    check(("stack overflow" in got or "not enough memory" in got) and code == 1, "can't dig too deep", got)
    for spin in ("while true do end", "local s = ('a'):rep(3000) s:find(('a-'):rep(40) .. 'b')", "while true do pcall(error) end"):
        got, code = run(spin, wait=30)
        check((got, code) == ("It got stuck", 3), "is stopped when it's stuck: " + spin, (got, code))
    got, code = run("error('oh no')")
    check("oh no" in got and code == 1, "says why it stopped", got)

print("script:", "failed" if fails else "passed")
sys.exit(bool(fails))
