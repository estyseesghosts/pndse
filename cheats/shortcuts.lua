-- L and R do something while you walk around. Hold B with either to leave it to
-- the game.
-- Each does one thing: a Key Item by its name, or heal or repel for free.
-- With L=A in the game's options, L stays A and only R works.
--@ group = Modern
--@ l = bicycle; none, heal, repel, bicycle, old_rod, good_rod, super_rod, vs_seeker, poke_radar; L
--@ r = repel; none, heal, repel, bicycle, old_rod, good_rod, super_rod, vs_seeker, poke_radar; R
local wanted = { [button.L] = option.l or "bicycle", [button.R] = option.r or "repel" }

for key, what in pairs(wanted) do
  if what == "none" then
    wanted[key] = nil
  elseif what ~= "heal" and what ~= "repel" then
    wanted[key] = item[what]
  end
end

on.hotkey(function(e)
  local what = wanted[e.button]
  if e.with_b or not what then return end
  if what == "heal" then
    party.heal()
  elseif what == "repel" then
    repel.steps = 250
  else
    bag.use(what)
  end
end)
