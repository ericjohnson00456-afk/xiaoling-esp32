#pragma once

inline constexpr char kBuiltinClockSource[] = R"LUA(local running=false
local elapsed=0
local redraw=0
local function draw()
    local ms=math.floor(elapsed)
    local cs=math.floor(ms/10)%100
    local s=math.floor(ms/1000)%60
    local m=math.floor(ms/60000)%100
    screen.begin(0x101820,{ordered=true})
    screen.rect(0,0,160,4,0x42c7a5)
    screen.text("计时器",8,10,0x42c7a5,{width=144})
    screen.text(string.format("%02d:%02d.%02d",m,s,cs),12,42,0xffffff,{width=136})
    screen.text("A:开始/暂停 上:清零",8,82,0xa5c5d5,{width=144})
    screen.text(running and "运行中" or "已暂停",8,104,running and 0x70cfff or 0xa5b5c5)
    screen.present()
end
function on_start()
    running=false;elapsed=0;redraw=0
    draw()
end
function on_tick(dt)
    if running then
        elapsed=elapsed+(dt or 20)
        redraw=redraw+1
        if redraw>=2 then redraw=0;draw() end
    end
end
function on_button_click(id)
    if id=="function" or id=="a" then
        running=not running;redraw=0
    elseif id=="up" or id=="down" then
        if not running then elapsed=0 end
    end
    draw()
end
)LUA";
inline constexpr char kBuiltinSnakeSource[] = R"LUA(local cols,rows,cell=16,11,8
local snake,food,dx,dy,acc,over,score,seed={{x=8,y=5}},{x=12,y=5},1,0,0,false,0,12345
local function occupied(tx,ty)
    for _,v in ipairs(snake) do if v.x==tx and v.y==ty then return true end end
    return false
end
local function place()
    local tx,ty
    for _=1,64 do
        seed=(seed*73+41)%9973;tx=seed%cols
        seed=(seed*73+41)%9973;ty=seed%rows
        if not occupied(tx,ty) then food={x=tx,y=ty};return end
    end
    for yy=0,rows-1 do
        for xx=0,cols-1 do
            if not occupied(xx,yy) then food={x=xx,y=yy};return end
        end
    end
end
local function reset()
    snake={{x=8,y=5}};dx=1;dy=0;acc=0;over=false;score=0;place()
end
local function step()
    local head=snake[1]
    local nx,ny=(head.x+dx)%cols,(head.y+dy)%rows
    if nx==food.x and ny==food.y then score=score+1;place()
    else table.remove(snake) end
    for _,v in ipairs(snake) do if v.x==nx and v.y==ny then over=true end end
    table.insert(snake,1,{x=nx,y=ny})
end
local function draw()
    screen.begin(0x101820,{ordered=true})
    screen.rect(0,0,160,4,0x42c7a5)
    screen.text("贪吃蛇 分数:"..score,6,8,0xffffff,{width=148})
    for y=0,rows-1 do for x=0,cols-1 do
        screen.rect(8+x*cell,24+y*cell,cell-1,cell-1,0x1d2b36)
    end end
    screen.rect(8+food.x*cell,24+food.y*cell,cell-1,cell-1,0xffcc66)
    for _,v in ipairs(snake) do screen.rect(8+v.x*cell,24+v.y*cell,cell-1,cell-1,0x42c7a5) end
    screen.text(over and "结束! A:重开" or "方向键移动 长按A退出",6,112,0xa5b5c5,{width=148})
    screen.present()
end
function on_start()
    seed=12345;reset();draw()
end
function on_tick(dt)
    if not over then
        acc=acc+1
        if acc>=9 then acc=0;step();draw() end
    end
end
function on_button_click(id)
    if over and (id=="function" or id=="a") then reset();draw();return end
    if id=="up" and dy~=1 then dx,dy=0,-1
    elseif id=="down" and dy~=-1 then dx,dy=0,1
    elseif id=="left" and dx~=1 then dx,dy=-1,0
    elseif id=="right" and dx~=-1 then dx,dy=1,0
    elseif id=="function" or id=="a" then if over then reset() end end
    draw()
end
)LUA";
