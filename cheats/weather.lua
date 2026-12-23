-- The same weather everywhere you go. Dark caves stay dark.
-- Settings: weather.sky = clear   clear, rain, snow, hail, sandstorm or fog
local wanted = sky[option.sky or "clear"]

on.weather(function(e)
  e.weather = wanted
end)
