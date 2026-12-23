-- Trainers bring stronger Pokemon.
-- Settings: tougher_trainers.percent = 120   of the usual level
--           tougher_trainers.allies = on     your battle partners too
local percent = option.percent or 120

on.trainer_party(function(e)
  if not e.ally or option.allies then
    e.level = math.min(math.max(e.level * percent // 100, 1), 100)
  end
end)
