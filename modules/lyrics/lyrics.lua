-- Lyrics for kWomo. The words come from a .lrc or .txt file beside the song, from inside the song itself, or from what
-- the Fetch lyrics module has saved. It only looks on your own computer. It never goes online, and couldn't.
local words = require "words"

local on, title, name, missing

local function track(e)
    title = e.artist ~= "" and e.title ~= "" and e.artist .. " - " .. e.title or e.artist .. e.title
    if on == e.path .. "\n" .. title then return end          -- the same song, told again
    on = e.path .. "\n" .. title
    name = words.name(e.artist, e.album or "", e.title)
    local found = words.beside(e.path) or words.inside(e.path) or words.fetched(name)
    missing = not found
    if found then return kwomo.show(title, found) end
    local file = (e.path:match("([^/\\]+)%.[^./\\]*$") or e.path:match("[^/\\]*$")) .. ".lrc"
    local lines = {"No words for this one.", "", "To add them, put a file called", file}
    for _, l in ipairs(e.artist ~= "" and {"beside the song, or turn on Fetch lyrics."}
        or {"beside the song.", "", "Fetch lyrics can't look it up, because the file doesn't say who the artist is."}) do lines[#lines + 1] = l end
    kwomo.show(title, lines)
end

while true do
    local e = kwomo.next()
    if e.event == "hello" then
        kwomo.show("", {"Play something."})
    elseif e.event == "time" and missing then
        local found = words.fetched(name)                     -- it has just been fetched
        if found then
            missing = false
            kwomo.show(title, found)
        end
    elseif e.event == "track" and e.path and not e.path:find("://", 1, true) then
        track(e)
    end
end
