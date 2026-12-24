-- Trainers bring stronger Pokemon.
-- The percentage is of the usual level.
--@ group = Challenge
--@ percent = 120; 10 to 500 by 5; Level %
--@ allies = off; on or off; Partners too
local percent = option.percent or 120

on.trainer_party(function(e)
  if not e.ally or option.allies then
    e.level = math.min(math.max(e.level * percent // 100, 1), 100)
  end
end)
