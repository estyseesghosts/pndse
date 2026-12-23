-- Your moves never miss. Moves that knock out in one hit still can.
on.accuracy(function(e)
  if e.side ~= side.FOE then e.chance = 1000 end
end)
