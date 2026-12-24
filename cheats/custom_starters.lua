-- Choose your own three to start with, by their National Pokedex numbers.
--@ group = Cheats
--@ first = 133; species; First
--@ second = 147; species; Second
--@ third = 246; species; Third
local chosen = { option.first or species.EEVEE, option.second or species.DRATINI,
                 option.third or species.LARVITAR }

on.starter(function(e)
  e.species = chosen[e.slot]
end)
