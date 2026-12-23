-- Berries need less time to grow. Ripe ones stay as long as ever.
-- Settings: berry_rate.percent = 25   of the usual time
on.berry_growth(function(e)
  e.percent = math.min(math.max(option.percent or 25, 0), 1000)
end)
