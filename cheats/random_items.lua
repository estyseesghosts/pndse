-- Items lying around, hidden ones included, are swapped for others. Each spot
-- always has the same one for as long as the seed does. Key Items, HMs and what
-- the story hands you stay as they are.
-- Settings: random_items.seed = 1
--           random_items.gifts = off   swap what people give you too
local seed = option.seed or 1

-- Balls and medicine, berries and things to hold, TMs.
local ranges = { { 1, 111 }, { 149, 327 }, { 328, 419 } }
local total = 0
for _, range in ipairs(ranges) do total = total + range[2] - range[1] + 1 end

local function swapped(place)
  local mixed = (place * 7919 + seed * 104729) % 2147483647
  mixed = (mixed * 48271 + 11) % 2147483647
  local left = mixed % total
  for _, range in ipairs(ranges) do
    local size = range[2] - range[1] + 1
    if left < size then return range[1] + left end
    left = left - size
  end
end

local function swap(e)
  e.item = swapped(e.place)
  if e.item >= 328 then e.count = 1 end
end

on.item_found(swap)
if option.gifts then on.item_given(swap) end
