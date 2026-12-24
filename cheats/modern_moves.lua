-- Moves as strong as later games made them.
--@ group = Modern
local power = {
  [move.TACKLE] = 40, [move.VINE_WHIP] = 45, [move.THUNDERBOLT] = 90, [move.THUNDER] = 110,
  [move.FLAMETHROWER] = 90, [move.FIRE_BLAST] = 110, [move.HEAT_WAVE] = 95, [move.OVERHEAT] = 130,
  [move.SURF] = 90, [move.HYDRO_PUMP] = 110, [move.ICE_BEAM] = 90, [move.BLIZZARD] = 110,
  [move.LEAF_STORM] = 130, [move.LEECH_LIFE] = 80, [move.KNOCK_OFF] = 65, [move.THIEF] = 60,
  [move.COVET] = 60, [move.HI_JUMP_KICK] = 130, [move.JUMP_KICK] = 100, [move.OUTRAGE] = 120,
  [move.PETAL_DANCE] = 120, [move.THRASH] = 120, [move.LICK] = 30, [move.SMOG] = 30,
  [move.DRACO_METEOR] = 130, [move.AURA_SPHERE] = 80, [move.DRAGON_PULSE] = 85, [move.POWER_GEM] = 80,
  [move.ENERGY_BALL] = 90, [move.FURY_CUTTER] = 40, [move.PIN_MISSILE] = 25, [move.WAKE_UP_SLAP] = 70,
}
local accuracy = {
  [move.TACKLE] = 100, [move.THUNDER_WAVE] = 90, [move.WILL_O_WISP] = 85, [move.TOXIC] = 90,
  [move.GLARE] = 100, [move.COTTON_SPORE] = 100, [move.SCARY_FACE] = 100, [move.RAPID_SPIN] = 100,
}

on.move_data(function(e)
  e.power = power[e.move] or e.power
  e.accuracy = accuracy[e.move] or e.accuracy
end)
