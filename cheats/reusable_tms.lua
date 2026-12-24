-- Teaching a move does not use up the TM.
--@ group = Modern
on.item_spend(function(e)
  if e.teaching then e.keep = true end
end)
