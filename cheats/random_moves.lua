-- The moves Pokemon learn by level are swapped for others. What each kind knows
-- from the start stays, so everyone can fight. The same for as long as the seed.
--@ group = Randomizers
--@ seed = 1; 0 to 99999; Seed
local seed = option.seed or 1

on.learn_move(function(e)
  if e.level == 1 then return end
  local mixed = (e.species * 7919 + e.level * 6151 + e.move * 389 + seed * 104729) % 2147483647
  local new = (mixed * 48271 + 11) % 2147483647 % 467 + 1
  if new ~= move.STRUGGLE then e.move = new end
end)
