-- More Coins from the Game Corner.
--@ group = Cheats
--@ percent = 300; 0 to 1000 by 50; Coins %
on.coins_won(function(e)
  e.amount = math.min(e.amount * (option.percent or 300) // 100, 50000)
end)
