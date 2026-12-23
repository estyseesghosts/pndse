-- L and R do something while you walk around. Hold B with either to leave it to
-- the game.
-- Settings: shortcuts.l = bicycle   a Key Item by its name, or heal or repel
--           shortcuts.r = repel     to do that for free
-- With L=A in the game's options, L stays A and only R works.
local wanted = { [button.L] = option.l or "bicycle", [button.R] = option.r or "repel" }

for key, what in pairs(wanted) do
  if what ~= "heal" and what ~= "repel" then wanted[key] = item[what] end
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
