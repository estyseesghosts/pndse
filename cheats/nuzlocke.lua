-- Nuzlocke rules. They start once you own a Poke Ball.
--   * Only the first wild Pokemon you meet in each area may be caught.
--   * One that faints is dead. It goes to the PC the next time you walk through
--     a door, for good, unless nobody else could fight.
-- Families you already had don't count and can't be caught. Shiny Pokemon don't
-- count and may always be caught. Set mode gives no free switch after a foe
-- faints. Each of these can be turned off.
-- For more, add no_battle_items and leader_cap. With menu = on, the menu shows
-- which areas are used up and who has died.
--@ group = Challenge
--@ dupes = on; on or off; Skip families you had
--@ shinies = on; on or off; Shinies don't count
--@ nicknames = on; on or off; Must nickname
--@ set_mode = on; on or off; Set mode
save.areas = {}
save.families = {}
save.dead = {}
save.started = false

if option.set_mode ~= false then set.set_mode = true end

local allowed, met, first_here = true, nil, nil

local function started()
  save.started = save.started or bag.has_ball()
  return save.started
end

local function had_family(species)
  local family = first_stage(species)
  if save.families[family] then return true end
  for i = 1, #party do
    local mon = party[i]
    if mon and not mon.egg and first_stage(mon.species) == family then return true end
  end
  return false
end

on.wild_battle(function(e)
  allowed, met, first_here = true, e.species, nil
  if not e.catchable or not started() then return end
  if e.shiny and option.shinies ~= false then return end
  if save.areas[e.area] then
    allowed = false
  elseif option.dupes ~= false and had_family(e.species) then
    allowed = false
  elseif bag.has_ball() then
    save.areas[e.area] = e.species
    first_here = e.area
  end
end)

on.ball_try(function(e)
  if not allowed then e.refuse = true end
end)

-- Safari and Sport Balls never ask, so those just miss.
on.catch_roll(function(e)
  if not allowed then e.shakes = 0 end
end)

on.battle_end(function(e)
  if e.result == result.CAUGHT and met then
    save.families[first_stage(met)] = true
    if first_here then save.areas[first_here] = -met end
  end
  allowed, met, first_here = true, nil, nil
end)

on.gift(function(e)
  save.families[first_stage(e.species)] = true
end)

on.nickname(function(e)
  if option.nicknames ~= false then e.required = true end
end)

on.fainted(function(e)
  local mon = e.side == side.PLAYER and party[e.slot]
  if mon and started() then save.dead[mon.id] = mon.name end
end)

-- Poison kills outside of battle too.
local function find_dead()
  if not save.started then return end
  for i = 1, #party do
    local mon = party[i]
    if mon and mon.hp == 0 and not mon.egg then save.dead[mon.id] = mon.name end
  end
end

on.step(find_dead)
on.blackout(find_dead)

on.map_enter(function(e)
  find_dead()
  if not e.warp then return end
  for i = #party, 1, -1 do
    local mon = party[i]
    if mon and save.dead[mon.id] then party.to_box(i) end
  end
end)

-- Older versions only kept `true` for an area or a death.
page("Nuzlocke", function()
  local rows, dead = {}, {}
  for _, name in pairs(save.dead) do
    dead[#dead + 1] = { name == true and "?" or name, "Fallen" }
  end
  for area, met_there in pairs(save.areas) do
    local note = "Used"
    if met_there ~= true then
      note = (met_there < 0 and "Caught " or "Missed ") .. species[math.abs(met_there)]
    end
    rows[#rows + 1] = { area_name(area), note }
  end
  table.sort(rows, function(a, b) return a[1] < b[1] end)
  for _, row in ipairs(dead) do rows[#rows + 1] = row end
  if #rows == 0 then rows[1] = save.started and "Nothing yet" or "Starts with your first Ball" end
  return rows
end)
