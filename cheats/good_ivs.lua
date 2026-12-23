-- New Pokemon of yours have good IVs. Ones you already own stay as they are.
-- Settings: good_ivs.at_least = 31   from 0 to 31
--           good_ivs.trainers = off  trainers' Pokemon too
local least = math.min(math.max(option.at_least or 31, 0), 31)
local names = { "iv_hp", "iv_attack", "iv_defense", "iv_speed", "iv_sp_attack", "iv_sp_defense" }

on.pokemon_made(function(e)
  if e.origin == origin.TRAINER and not option.trainers then return end
  for _, name in ipairs(names) do
    e[name] = math.max(e[name], least)
  end
end)
