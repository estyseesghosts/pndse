-- Pokemon that only came from events turn up in the grass, very rarely and only
-- once you have enough Badges.
-- Settings: event_pokemon.one_in = 300
--           event_pokemon.badges = 8
local one_in = math.max(option.one_in or 300, 1)
local rare = { species.MEW, species.CELEBI, species.JIRACHI, species.DEOXYS, species.PHIONE,
               species.MANAPHY, species.DARKRAI, species.SHAYMIN, species.ARCEUS }

on.wild_pick(function(e)
  if e.method == method.GRASS and badges() >= (option.badges or 8) and roll(one_in) == 1 then
    e.species = rare[roll(#rare)]
    e.level = 50
  end
end)
