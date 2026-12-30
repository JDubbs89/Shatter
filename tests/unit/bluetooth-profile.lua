-- Exercise the installed event hook with the WirePlumber device API stubbed.
local hook
local mode = "quality"
Settings = { get_string = function (key)
  assert (key == "bluetooth.profile-preference")
  return mode
end }
function SimpleEventHook (spec)
  return { register = function () hook = spec end }
end
function Constraint (args) return args end
function EventInterest (args) return args end
package.preload["common-utils"] = function ()
  return { parseParam = function (p, kind)
    assert (kind == "EnumProfile")
    return p
  end }
end
dofile ("packaging/wireplumber/shatter-bluetooth.lua")
assert (hook.before[1] == "device/find-stored-profile")
assert (hook.interests[1][1][3] == "select-profile")

local device = { properties = { ["device.api"] = "bluez5" } }
local function select_profile (profiles)
  function device:iterate_params (kind)
    assert (kind == "EnumProfile")
    local i = 0
    return function () i = i + 1; return profiles[i] end
  end
  local result
  hook.execute ({
    get_subject = function () return device end,
    set_data = function (_, key, value)
      assert (key == "selected-profile")
      result = value
    end
  })
  return result
end

local voice = { name = "headset-head-unit", available = "yes", priority = 9999 }
local sbc = { name = "a2dp-sink", description = "Playback (codec SBC)", available = "yes" }
local xq = { name = "a2dp-sink-sbc_xq", available = "yes" }
local ldac = { name = "a2dp-sink-ldac", available = "yes" }
local auto = { name = "a2dp-auto-prefer-quality", available = "yes" }
local le = { name = "bap-sink", available = "yes" }
assert (select_profile ({voice, sbc, xq, ldac, auto}) == auto)
assert (select_profile ({xq, ldac, sbc}) == ldac)
ldac.available = "no"
assert (select_profile ({sbc, ldac, xq}) == xq)
assert (select_profile ({voice, ldac, sbc}) == sbc)
assert (select_profile ({voice, le}) == le)
assert (select_profile ({voice, ldac, {name = "a2dp-source"}}) == nil)
assert (select_profile ({}) == nil)
ldac.available = "unknown"
assert (select_profile ({ldac, sbc}) == sbc)
assert (select_profile ({ldac}) == ldac)
local low = { name = "a2dp-auto-prefer-latency", available = "yes" }
local ll = { name = "a2dp-sink-aptx_ll", available = "yes" }
ldac.available = "yes"
assert (select_profile ({low, ll, auto}) == auto)
mode = "latency"
assert (select_profile ({voice, ldac, ll, auto, low}) == low)
low.available = "no"
assert (select_profile ({low, sbc, ll, auto}) == ll)
assert (select_profile ({ldac, sbc, voice}) == sbc)
assert (select_profile ({ldac, voice}) == ldac)
assert (select_profile ({voice}) == nil)
mode = "quality"
assert (select_profile ({sbc, ll, ldac}) == ldac)
device.properties["device.api"] = "alsa"
assert (select_profile ({auto, sbc}) == nil)
