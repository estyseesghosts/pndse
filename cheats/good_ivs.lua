-- New Pokemon of yours have good IVs. Ones you already own stay as they are.
--@ group = Cheats
--@ at_least = 31; 0 to 31; At least
--@ trainers = off; on or off; Trainers too
local least = math.min(math.max(option.at_least or 31, 0), 31)
local names = { "iv_hp", "iv_attack", "iv_defense", "iv_speed", "iv_sp_attack", "iv_sp_defense" }

on.pokemon_made(function(e)
  if e.origin == origin.TRAINER and not option.trainers then return end
  for _, name in ipairs(names) do
    e[name] = math.max(e[name], least)
  end
end)
