-- Finds a song's words: in a file beside it, inside it, or among what Fetch lyrics has saved.
local words = {}

local MOST = 4 << 20

local function cut(s) return (s:gsub("^%s+", ""):gsub("%s+$", "")) end

-- [01:02.50] at the start of a line: its time, and where the rest of the line begins.
local function stamp(line)
    local min, sec, frac, past = line:match("^%[(%d+):(%d%d?)[.:](%d%d?%d?)%]()")
    if not min then min, sec, past = line:match("^%[(%d+):(%d%d?)%]()") end
    if min then return tonumber(min) * 60 + tonumber(sec) + (frac and tonumber("0." .. frac) or 0), past end
end

-- The lines to show: timed if the text has times in it, plain if not. Nil if there's nothing.
function words.lines(text)
    text = text:gsub("\r\n", "\n"):gsub("\r", "\n"):gsub("^[\n\0 ]+", ""):gsub("[\n\0 ]+$", "")
    local timed, plain, any, sooner = {}, {}, false, nil
    for row in (text .. "\n"):gmatch("([^\n]*)\n") do
        local line = cut(row)
        sooner = sooner or line:lower():match("^%[offset:%s*([+-]?%d+)%s*%]")
        local at = {}
        while true do
            local t, past = stamp(line)
            if not t then break end
            at[#at + 1] = t
            line = cut(line:sub(past))
        end
        line = cut(line:gsub("<%d+:%d%d?[.:]?%d*>", " "):gsub("%s+", " "))      -- a time for each word. Lines are enough for us
        for _, t in ipairs(at) do timed[#timed + 1] = {at = t, text = line, n = #timed} end
        if #at == 0 and not line:match("^%[[%a#]+:.*%]$") then                  -- not [ar:Artist] and the like
            plain[#plain + 1] = line
            any = any or line ~= ""
        end
    end
    if #timed > 0 then
        local back = tonumber(sooner or 0) / 1000
        for _, l in ipairs(timed) do l.at = math.max(0, l.at - back) end
        table.sort(timed, function(a, b) return a.at < b.at or (a.at == b.at and a.n < b.n) end)
        for _, l in ipairs(timed) do l.n = nil end
        return timed
    end
    return any and plain or nil
end

local function first(read)
    for _, ending in ipairs {".lrc", ".LRC", ".txt"} do
        local raw = read(ending)
        local found = raw and words.lines(kwomo.text(raw))
        if found then return found end
    end
end

function words.beside(path)
    local base = path:match("^(.*[^/\\])%.[^./\\]*$") or path
    return first(function(ending) return kwomo.read(base .. ending, 0, MOST) end)
end

-- The name Fetch lyrics saves a song's words under, less the ending.
function words.name(artist, album, title)
    return "words/" .. kwomo.safe(artist) .. "/" .. kwomo.safe(album) .. "/" .. kwomo.safe(title)
end

function words.fetched(name)
    return first(function(ending) return ending ~= ".LRC" and kwomo.load(name .. ending, "fetch-lyrics") or nil end)
end

local function seven(s)
    local a, b, c, d = s:byte(1, 4)
    return a << 21 | b << 14 | c << 7 | d
end

-- The words in an MP3's tag.
local function id3(path)
    local head = kwomo.read(path, 0, 10) or ""
    if #head < 10 or not head:match("^ID3[\2-\4]") then return end
    local version, flags, last = head:byte(4), head:byte(6), 10 + seven(head:sub(7))
    local at = 10
    if version > 2 and flags & 0x40 ~= 0 then
        local size = kwomo.read(path, at, 4) or ""
        if #size < 4 then return end
        at = at + (version == 3 and 4 + (">I4"):unpack(size) or seven(size))
    end
    local short = version == 2
    local long = short and 6 or 10
    while at + 10 < last do
        local h = kwomo.read(path, at, long) or ""
        if #h < long or h:byte(1) == 0 then return end
        local name = h:sub(1, short and 3 or 4)
        local size = short and (">I3"):unpack(h, 4) or version == 4 and seven(h:sub(5, 8)) or (">I4"):unpack(h, 5)
        local how = short and 0 or h:byte(10)
        at = at + long
        if (name == "USLT" or name == "ULT") and how & (version == 4 and 0x0C or 0xC0) == 0 and size > 5 and size < MOST then
            local d = kwomo.read(path, at, size) or ""
            if version == 4 and how & 1 ~= 0 then d = d:sub(5) end
            if flags & 0x80 ~= 0 or (version == 4 and how & 2 ~= 0) then d = d:gsub("\xff\0", "\xff") end
            local kind, text = d:byte(1), nil
            d = d:sub(5)                         -- after the language comes a description, then the words
            if kind == 1 or kind == 2 then
                local e = 1
                while e < #d and d:sub(e, e + 1) ~= "\0\0" do e = e + 2 end
                text = d:sub(e + 2)
                local mark = text:sub(1, 2)
                if kind == 2 then text = kwomo.text(text, "utf-16be")
                elseif mark == "\xff\xfe" or mark == "\xfe\xff" then text = kwomo.text(text)
                else text = kwomo.text(d:sub(1, 2) .. text) end      -- some only say once which way round it is
            else
                text = kwomo.text(d:match("^[^\0]*\0(.*)$") or d)
            end
            local found = words.lines(text)
            if found then return found end
        end
        at = at + size
    end
end

local function flac(path, at)
    if kwomo.read(path, at, 4) ~= "fLaC" then return end
    at = at + 4
    while true do
        local h = kwomo.read(path, at, 4) or ""
        if #h < 4 then return end
        local kind, size = h:byte(1), (">I3"):unpack(h, 2)
        at = at + 4
        if kind & 127 == 4 then
            local d, got, p = kwomo.read(path, at, size) or "", {}, 1
            local function piece()
                if p + 3 > #d then return end
                local n
                n, p = ("<I4"):unpack(d, p)
                if p + n - 1 > #d then return end
                p = p + n
                return d:sub(p - n, p - 1)
            end
            if not piece() or p + 3 > #d then return end                          -- who made the file
            p = p + 4
            for c in piece do
                local key, value = c:match("^([^=]*)=(.*)$")
                if key then got[key:upper()] = value end
            end
            for _, key in ipairs {"SYNCEDLYRICS", "LYRICS", "UNSYNCEDLYRICS", "UNSYNCED LYRICS"} do
                local found = got[key] and words.lines(got[key])
                if found then return found end
            end
            return
        end
        if kind & 128 ~= 0 then return end
        at = at + size
    end
end

function words.inside(path)
    local found = id3(path)
    if found then return found end
    local head = kwomo.read(path, 0, 10) or ""
    if #head == 10 and head:sub(1, 3) == "ID3" then           -- some FLACs have one of these in front
        return flac(path, 10 + seven(head:sub(7)) + (head:byte(6) & 0x10 ~= 0 and 10 or 0))
    end
    return flac(path, 0)
end

return words
