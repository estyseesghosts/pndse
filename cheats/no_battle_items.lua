-- No medicine or battle items in battle. Balls still work.
--@ group = Challenge
on.battle_item(function(e)
  e.refuse = true
end)
