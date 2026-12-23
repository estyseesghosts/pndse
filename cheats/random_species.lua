-- Every kind of Pokemon is swapped for another one, wild, gift and trainer's
-- alike. The swaps stay the same for as long as the seed does.
-- Settings: random_species.seed = 1
--           random_species.trainers = off   leave trainers as they are
local COUNT = 493
local seed = (option.seed or 1) % 100000

-- Doubles as a shuffle: a step that shares no factor with 493 visits every
-- species once, so no two are swapped for the same one.
local step = seed * 7 % (COUNT - 1) + 1
while step % 17 == 0 or step % 29 == 0 do step = step + 1 end
local offset = seed * 131 % COUNT

local function swap(number)
  return ((number - 1) * step + offset) % COUNT + 1
end

local function swap_event(e)
  e.species = swap(e.species)
end

on.wild_pick(swap_event)
on.gift(swap_event)
if option.trainers ~= false then on.trainer_party(swap_event) end
