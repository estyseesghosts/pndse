-- Berries need less time to grow. Ripe ones stay as long as ever.
-- The percentage is of the usual time.
--@ group = Cheats
--@ percent = 25; 0 to 1000 by 5; Time needed %
on.berry_growth(function(e)
  e.percent = math.min(math.max(option.percent or 25, 0), 1000)
end)
