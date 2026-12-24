-- Everything a shop sells for money costs less. Nothing goes below 1.
-- The percentage is of the usual price.
--@ group = Cheats
--@ percent = 50; 0 to 100 by 5; Price %
local percent = option.percent or 50

on.shop_price(function(e)
  e.price = math.min(math.max(e.price * percent // 100, 1), 999999)
end)
