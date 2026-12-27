-- Fetch lyrics for kWomo. Goes through the open list and gets the words from lrclib.net, for the Lyrics module to show.
--
-- It sends the artist, title, album and length of each song, and nothing else. It saves only in its own folder:
-- words/artist/album/title.lrc (or .txt if the words have no times), and misses.txt, so it doesn't keep asking.
local words = require "lyrics:words"

local SITE = "https://lrclib.net/api/get"
local APART = 0.7              -- seconds from one question to the next. LRCLIB allows about 90 a minute
local REST = 0.3               -- and at least this long after an answer
local AGAIN = 90 * 86400       -- ask again about a song it didn't have after this long

local missed = {}
local last, shown = -1000, -1000
local found, none, had = 0, 0, 0

local function rest(seconds)                     -- what kWomo says meanwhile can wait: it says it all again
    local till = kwomo.clock() + seconds
    while till > kwomo.clock() do kwomo.next(till - kwomo.clock()) end
end

local function count(n)
    local s = tostring(n)
    while true do
        local more, any = s:gsub("^(%d+)(%d%d%d)", "%1,%2")
        if any == 0 then return s end
        s = more
    end
end

local function show(lines)
    shown = kwomo.clock()
    for _, l in ipairs {"", "It sends lrclib.net only the artist, title, album and length.",
        "Close this window to stop. It carries on from there next time."} do lines[#lines + 1] = l end
    kwomo.show("Fetch lyrics", lines)
end

local function tally()
    return "Found " .. count(found) .. ". No words for " .. count(none) .. "." .. (had > 0 and " " .. count(had) .. " had their own." or "")
end

local function stop(why)
    show {why .. ". Stopped."}
    while true do kwomo.next() end
end

-- What it remembers

local function key(artist, album, title)
    return artist .. "\n" .. album .. "\n" .. title
end

local function remember()
    for line in (kwomo.load("misses.txt") or ""):gmatch("[^\n]+") do
        local m = kwomo.json(line)               -- nil for the last line, if it was cut short
        if type(m) == "table" and #m == 5 and math.type(m[1]) then
            missed[key(tostring(m[3]), tostring(m[4]), tostring(m[5]))] = {when = m[1], why = m[2]}
        end
    end
end

local function miss(song, why)
    missed[song.key] = {when = kwomo.time(), why = why}
    if not kwomo.append("misses.txt", kwomo.encode({kwomo.time(), why, song.a, song.b, song.t}) .. "\n") then stop "Can't save" end
end

local function knownMiss(k)
    local m = missed[k]
    return m and (m.why == "instrumental" or kwomo.time() - m.when < AGAIN)
end

-- Asking

-- What LRCLIB has: a table, false if it has nothing, or nil if it's having trouble, perhaps only with this song.
-- Waits its turn, and as long as it's told to.
local function ask(about)
    local tries, wait = 0, 5
    while true do
        rest(math.max(REST, last + APART - kwomo.clock()))
        last = kwomo.clock()
        local status, body, hold = kwomo.get(SITE, about)
        if status == 200 then
            local got = kwomo.json(body)
            if type(got) == "table" then return got end
            tries = tries + 1
        elseif status == 400 or status == 404 then
            return false
        elseif status == 401 or status == 403 then
            stop("lrclib.net said no (" .. status .. ")")
        elseif status == 429 then
            hold = math.max(1, hold or 60) * (1 + math.random() * .3)
            show {("lrclib.net asked for a rest. Carrying on in %d seconds."):format(math.ceil(hold))}
            rest(hold)
            goto again
        elseif status then
            tries = tries + 1
        else
            show {"Can't reach lrclib.net. Trying again soon."}
        end
        if tries >= 3 then return nil end
        rest(wait * (1 + math.random() * .3))
        wait = math.min(wait * 2, 300)
        ::again::
    end
end

local function fetch(song)
    local about = {artist_name = song.artist, track_name = song.title, duration = song.length}
    local got
    if song.album ~= "" then
        about.album_name = song.album
        got = ask(about)
        if got == nil then return end
        about.album_name = nil
    end
    got = got or ask(about)                      -- albums go by many names. The length still has to match
    if got == nil then return end
    got = got or {}
    local timed, plain = got.syncedLyrics, got.plainLyrics
    local function keep(ending, text)
        if type(text) ~= "string" or kwomo.trim(text) == "" then return false end
        if not kwomo.save(song.name .. ending, kwomo.trim(text) .. "\n") then stop "Can't save" end
        found = found + 1
        return true
    end
    if keep(".lrc", timed) or keep(".txt", plain) then return end
    miss(song, got.instrumental and "instrumental" or "none")
    none = none + 1
end

-- Going through the list

-- The open list, a page at a time, and from the top again if it changes on the way.
local function songs()
    local all, start, same = {}, 0, nil
    while true do
        kwomo.list(start)
        local page
        repeat page = kwomo.next() until page.event == "list" and page.from == start
        if start > 0 and page.list ~= same then
            all, start = {}, 0
            rest(1)
        else
            same = page.list
            for _, s in ipairs(page.songs) do all[#all + 1] = s end
            start = start + #page.songs
            if #page.songs == 0 or start >= page.of then return all end
        end
    end
end

-- Once through. Says how many couldn't be looked up, for want of an artist or a length.
local function round()
    local todo, seen, unread = {}, {}, 0
    for _, s in ipairs(songs()) do
        local length = math.floor(s.seconds + .5)
        if s.path:find("://", 1, true) then
            -- a stream
        elseif s.artist == "" or s.title == "" or s.seconds == 0 then
            unread = unread + 1
        else
            s.a, s.b, s.t = kwomo.fold(kwomo.trim(s.artist)), kwomo.fold(kwomo.trim(s.album)), kwomo.fold(kwomo.trim(s.title))
            s.key, s.length, s.name = key(s.a, s.b, s.t), length, words.name(s.artist, s.album, s.title)
            if length >= 1 and length <= 3600 and not seen[s.key] and not knownMiss(s.key) and not kwomo.has(s.name .. ".lrc") and not kwomo.has(s.name .. ".txt") then
                seen[s.key] = true
                todo[#todo + 1] = s
            end
        end
    end
    found, none, had = 0, 0, 0
    local began, asked = kwomo.clock(), 0
    for n, s in ipairs(todo) do
        local left = ""
        if asked >= 10 then
            local minutes = (kwomo.clock() - began) / (n - 1) * (#todo - n + 1) / 60
            left = "About " .. (minutes > 90 and ("%.1f hours"):format(minutes / 60) or math.max(1, math.floor(minutes + .5)) .. " min") .. " to go."
        end
        if kwomo.clock() - shown > 1 or n == 1 then
            show {count(n) .. " of " .. count(#todo) .. ": " .. s.artist .. " - " .. s.title, tally(), left}
        end
        if words.beside(s.path) or words.inside(s.path) then
            had = had + 1
        else
            asked = asked + 1
            fetch(s)
        end
    end
    local done = {#todo > 0 and "Done." or "Nothing new to look up.", #todo > 0 and tally() or ""}
    if unread > 0 then done[#done + 1] = count(unread) .. " skipped: the files don't say who the artist is, or kWomo is still reading them." end
    show(done)
    return unread
end

kwomo.next()                                     -- hello
remember()
local before
while true do
    local unread = round()
    if unread > 0 and unread ~= before then      -- kWomo is still reading them
        before = unread
        rest(20)
    else                                         -- wait for another song, in case the list has changed
        before = nil
        while kwomo.next(0) do end
        repeat until kwomo.next().event == "track"
    end
end
