-- More Coins from the Game Corner.
-- Settings: coin_rate.percent = 300
on.coins_won(function(e)
  e.amount = math.min(e.amount * (option.percent or 300) // 100, 50000)
end)
