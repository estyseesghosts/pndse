-- Now and then a wild Pokemon from another version turns up in the grass.
--@ group = Cheats
--@ one_in = 10; 1 to 1000; One in
local one_in = math.max(option.one_in or 10, 1)

-- The ones each game cannot give you in the wild.
local guests
if game.id == "heartgold" then
  guests = { species.VULPIX, species.MEOWTH, species.LEDYBA, species.TEDDIURSA,
             species.DELIBIRD, species.SKARMORY }
elseif game.id == "soulsilver" then
  guests = { species.GROWLITHE, species.MANKEY, species.SPINARAK, species.GLIGAR,
             species.MANTINE, species.PHANPY }
else
  guests = { species.GLAMEOW, species.STUNKY, species.MURKROW, species.MISDREAVUS,
             species.TRAPINCH, species.VULPIX }
end

on.wild_pick(function(e)
  if e.method == method.GRASS and roll(one_in) == 1 then
    e.species = guests[roll(#guests)]
  end
end)
