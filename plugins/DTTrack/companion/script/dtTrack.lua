-- dtTrack.lua: DT Track's companion controller script. Protocol: plugins/DTTrack/src/mpc_link.h.
-- Frames: 7D 44 54 <kind> <more> <text> (F0/F7 are added and removed by the MPC). Text: fields joined
-- by "|", with "%", "|" and bytes outside 0x20..0x7E written as %HH. Licence: GPL-3.0-or-later.

local VERSION = "1.0"
local PROTOCOL = "1"
local port = 0

local pending = ""
local pendingKind = nil
local template = nil      -- the template track's file while a build runs
local origin = nil        -- the track BUILD was pressed on

local function escape(s)
    return (tostring(s):gsub(".", function(c)
        local b = c:byte()
        if b < 32 or b > 126 or c == "%" or c == "|" then return string.format("%%%02X", b) end
    end))
end

local function unescape(s)
    return (s:gsub("%%(%x%x)", function(h) return string.char(tonumber(h, 16)) end))
end

local function split(text)
    local out = {}
    for field in (text .. "|"):gmatch("([^|]*)|") do out[#out + 1] = unescape(field) end
    return out
end

local function send(kind, fields)
    local parts = {}
    for i, f in ipairs(fields) do parts[i] = escape(f) end
    local text = table.concat(parts, "|")
    local at = 1
    repeat
        local chunk = text:sub(at, at + 199)
        at = at + 200
        local more = at <= #text
        dtTrack.midiOut.SendMIDISysex(string.char(0x7D, 0x44, 0x54) .. kind .. (more and "1" or "0") .. chunk, port)
    until not more
end

local function feedback(primary, secondary)
    pcall(mpc.ui.ShowTUIFeedback, primary, secondary or "")
end

local function fail(err)
    send("F", { tostring(err) })
end

-- B: save the current track (the one BUILD was pressed on) as the template, then ask for the first track.
local function onBuild(f)
    template = f[2]
    origin = mpc.tracks.GetCurrentTrackName()
    if mpc.tracks.currentTrack.Type.value ~= "Plugin" then return fail("the current track is not a DT Track track") end
    if not mpc.project.SaveTrack(origin, template) then return fail("could not save " .. tostring(template)) end
    send("N", {})
end

-- T: make one track: a new plugin track, the template loaded into it (no clips, no arrangement), its
-- channel strip reset (no inserts or sends from the template), then its name and colour.
local function onTrack(f)
    local name, colour = f[1], tonumber(f[2])
    local before = mpc.tracks.normalTracks.Count.value
    mpc.tracks.CreateTrack("Plugin")
    mpc.engine.SyncThreads()
    if mpc.tracks.normalTracks.Count.value <= before then return fail("the MPC made no new track (track limit?)") end
    if not mpc.project.LoadTrack(template, false, false) then return fail("could not load the template") end
    mpc.engine.SyncThreads()
    local current = mpc.tracks.GetCurrentTrackName()
    mpc.tracks.ResetTrackChannelStrip(current)
    mpc.tracks.currentTrack.Name.value = name
    mpc.engine.SyncThreads()
    if colour then mpc.tracks.SetTrackColour(mpc.tracks.GetCurrentTrackName(), colour) end
end

-- D: the build ended (made, error).
local function onDone(f)
    local made, err = tonumber(f[1]) or 0, f[2] or ""
    if origin then pcall(mpc.tracks.SetCurrentTrack, origin) end
    template, origin = nil, nil
    if err == "" then
        feedback("DT Track", "Built " .. made .. (made == 1 and " track" or " tracks"))
    else
        pcall(mpc.ui.popups.ShowInfoPopup, "DT Track: BUILD stopped",
            "Made " .. made .. (made == 1 and " track" or " tracks") .. ". " .. err, "")
    end
end

-- A: add takes to the sample pool (path, name, path, name, ...).
local function onAdd(f)
    local added = 0
    for i = 1, #f - 1, 2 do
        if pcall(mpc.samples.AddSample, f[i], f[i + 1]) then added = added + 1 end
    end
    feedback("DT Track", "Added " .. added .. (added == 1 and " take" or " takes") .. " to the pool")
end

local handlers = {
    H = function(f) end,   -- the plugin's hello (protocol, version, device): nothing to answer
    B = onBuild,
    T = onTrack,
    D = onDone,
    A = onAdd,
    M = function(f) feedback(f[1] or "", f[2] or "") end,
}

function dtTrack.OnLoad()
    dtTrack.mappings.script.SetHandleSysex(true)
    send("h", { PROTOCOL, VERSION })
end

function dtTrack.OnUnload()
    dtTrack.mappings.script.SetHandleSysex(false)
end

function dtTrack.HandleMIDISysex(s)
    if #s < 5 or s:byte(1) ~= 0x7D or s:byte(2) ~= 0x44 or s:byte(3) ~= 0x54 then return end
    local kind, more = s:sub(4, 4), s:sub(5, 5) == "1"
    if kind ~= pendingKind then pending = "" end
    pendingKind = kind
    pending = pending .. s:sub(6)
    if more then return end
    local text = pending
    pending, pendingKind = "", nil
    local handler = handlers[kind]
    if not handler then return end
    local ok, err = pcall(handler, split(text))
    if not ok and (kind == "B" or kind == "T") then fail(err) end
end
