-- Items you use are never used up: medicine, balls, Repels, TMs, all of it.
on.item_spend(function(e)
  e.keep = true
end)
