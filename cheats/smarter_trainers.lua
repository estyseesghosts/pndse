-- Trainers think before they act, and their Pokemon hold something useful.
--@ group = Challenge
--@ items = on; on or off; Held Berries
--@ medicine = off; on or off; Full Restores
on.trainer_ai(function(e)
  e.basic, e.strong, e.expert = true, true, true
end)

if option.items ~= false then
  on.moveset(function(e)
    if e.origin == origin.TRAINER and e.item == 0 and e.level >= 15 then
      e.item = e.level >= 30 and item.SITRUS_BERRY or item.ORAN_BERRY
    end
  end)
end

if option.medicine then
  on.trainer_item(function(e)
    if e.item == 0 and e.slot == 1 then e.item = item.FULL_RESTORE end
  end)
end
