-- Pokemon that evolve when traded do so by growing a level instead. The ones
-- that must hold something still have to hold it.
-- Settings: trade_evolutions.level = 36   the first level this works at
local first_level = option.level or 36

local plain = {
  [species.KADABRA] = species.ALAKAZAM, [species.MACHOKE] = species.MACHAMP,
  [species.GRAVELER] = species.GOLEM, [species.HAUNTER] = species.GENGAR,
}
local holding = {
  [species.POLIWHIRL] = { [item.KINGS_ROCK] = species.POLITOED },
  [species.SLOWPOKE] = { [item.KINGS_ROCK] = species.SLOWKING },
  [species.ONIX] = { [item.METAL_COAT] = species.STEELIX },
  [species.SCYTHER] = { [item.METAL_COAT] = species.SCIZOR },
  [species.SEADRA] = { [item.DRAGON_SCALE] = species.KINGDRA },
  [species.PORYGON] = { [item.UPGRADE] = species.PORYGON2 },
  [species.PORYGON2] = { [item.DUBIOUS_DISC] = species.PORYGON_Z },
  [species.RHYDON] = { [item.PROTECTOR] = species.RHYPERIOR },
  [species.ELECTABUZZ] = { [item.ELECTIRIZER] = species.ELECTIVIRE },
  [species.MAGMAR] = { [item.MAGMARIZER] = species.MAGMORTAR },
  [species.DUSCLOPS] = { [item.REAPER_CLOTH] = species.DUSKNOIR },
  [species.CLAMPERL] = { [item.DEEPSEATOOTH] = species.HUNTAIL,
                         [item.DEEPSEASCALE] = species.GOREBYSS },
}

on.evolution(function(e)
  if e.into ~= 0 or e.item ~= 0 then return end
  local by_item = holding[e.species]
  if by_item then
    e.into = by_item[e.held] or 0
  elseif e.level >= first_level then
    e.into = plain[e.species] or 0
  end
end)
