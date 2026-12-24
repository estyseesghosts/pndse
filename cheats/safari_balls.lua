-- More Safari Balls each time you go in.
--@ group = Cheats
--@ count = 99; 1 to 99; Balls
on.safari_balls(function(e)
  e.balls = math.min(math.max(option.count or 99, 1), 99)
end)
