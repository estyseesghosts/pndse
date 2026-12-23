-- Everything a shop sells for money costs less. Nothing goes below 1.
-- Settings: shop_sale.percent = 50   of the usual price
local percent = option.percent or 50

on.shop_price(function(e)
  e.price = math.min(math.max(e.price * percent // 100, 1), 999999)
end)
