-- WirePlumber owns profile changes. Select before saved device state is restored
-- and leave application of the profile to the standard device/apply-profile hook.
local utils = require ("common-utils")

-- Older PipeWire versions expose individual codecs without an automatic
-- quality profile. Keep unfamiliar codecs eligible and break ties by priority.
local function preference (profile, latency)
  local name = profile.name
  if name == "a2dp-auto-prefer-latency" then return latency and 100 or nil end
  if name == "a2dp-auto-prefer-quality" then return latency and 1 or 100 end
  if name ~= "a2dp-sink" and not name:match ("^a2dp%-sink%-") and
     name ~= "bap-sink" and not name:match ("^bap%-sink%-") then return nil end

  -- The first codec may have a bare profile name and only a description.
  local codec = (name .. " " .. (profile.description or "")):lower ():gsub ("[%s_%-]", "")
  if latency then
    -- These are preferences for older stacks, not measured device delays.
    if codec:find ("aptxll") or codec:find ("aptxlowlatency") then return 80 end
    if codec:find ("opusg") or codec:find ("faststream") then return 70 end
    if name:match ("^bap%-sink") then return 60 end
    if codec:find ("aptx") and not codec:find ("aptxhd") then return 50 end
    if codec:find ("sbc") then return 40 end
    if codec:find ("ldac") or codec:find ("aptxhd") then return 10 end
    return 20
  end
  if codec:find ("ldac") then return 60 end
  if codec:find ("aptxhd") or codec:find ("lc3plus") then return 50 end
  if codec:find ("duplex") or codec:find ("faststream") then return 5 end
  if codec:find ("aac") or codec:find ("aptx") or codec:find ("sbcxq") then return 30 end
  if codec:find ("sbc") then return 10 end
  return 30
end

SimpleEventHook {
  name = "shatter/select-bluetooth-playback",
  before = { "device/find-stored-profile", "device/find-preferred-profile",
             "device/find-best-profile", "device/apply-profile" },
  interests = {
    EventInterest { Constraint { "event.type", "=", "select-profile" } }
  },
  execute = function (event)
    local device = event:get_subject ()
    if device.properties["device.api"] ~= "bluez5" then return end

    -- WirePlumber re-runs select-profile on preference changes and reconnects.
    local latency = Settings.get_string ("bluetooth.profile-preference") == "latency"
    local best, score
    for param in device:iterate_params ("EnumProfile") do
      local profile = utils.parseParam (param, "EnumProfile")
      if profile and profile.name and profile.available ~= "no" then
        local rank = preference (profile, latency)
        if rank then
          if profile.available == "yes" then rank = rank + 1000 end
          if not best or rank > score or
              (rank == score and (profile.priority or 0) > (best.priority or 0)) then
            best, score = profile, rank
          end
        end
      end
    end
    if best then event:set_data ("selected-profile", best) end
  end
}:register ()
