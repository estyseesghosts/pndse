-- More Safari Balls each time you go in.
-- Settings: safari_balls.count = 99
on.safari_balls(function(e)
  e.balls = math.min(math.max(option.count or 99, 1), 99)
end)
