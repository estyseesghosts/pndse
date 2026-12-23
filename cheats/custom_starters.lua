-- Choose your own three to start with, by their National Pokedex numbers.
-- Settings: custom_starters.first = 133
--           custom_starters.second = 147
--           custom_starters.third = 246
local chosen = { option.first or species.EEVEE, option.second or species.DRATINI,
                 option.third or species.LARVITAR }

on.starter(function(e)
  e.species = chosen[e.slot]
end)
