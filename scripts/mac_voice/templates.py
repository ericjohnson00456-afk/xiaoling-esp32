"""Optional parametric previews. Only constants from a fixed vocabulary enter Lua."""

import json
import re


def final_text(line):
    # Short final IAT messages in the device's existing serial RX log.
    _, marker, payload = line.partition(b"WS RX text[0]: ")
    if not marker:
        return ""
    try:
        obj = json.loads(payload.split(b"\x1b", 1)[0])
        data = obj.get("data")
        if isinstance(data, dict) and data.get("sub") == "iat" and data.get("is_last"):
            text = data.get("text")
            return text if isinstance(text, str) else ""
    except (ValueError, AttributeError):
        pass
    return ""


def number(s):
    if s.isascii():
        return min(999, int(s))
    digits = "零一二三四五六七八九"
    s = s.replace("两", "二")
    if "十" in s:
        a, _, b = s.partition("十")
        return 10 * (digits.index(a) if a else 1) + (digits.index(b) if b else 0)
    return digits.index(s)


def generate(text):
    s = re.sub(r"[，。！？、\s]", "", text)
    if not re.search("生成|创建|做个|做一|开发|制作|设计", s):
        return None
    color = next(
        (
            v
            for k, v in [
                ("蓝", "0x76C5FF"),
                ("紫", "0xC6ABFF"),
                ("红", "0xFF8376"),
                ("黄", "0xFFD56D"),
                ("橙", "0xFFAA62"),
            ]
            if k in s
        ),
        "0x89E5B4",
    )
    numeric = r"([0-9]{1,3}|[一二两三四五六七八九]?十[一二三四五六七八九]?|[一二两三四五六七八九])"
    if re.search("骰|色子|筛子|塞子|随机数|1[~到至]6的数字|一到六的数字", s):
        kind, title = "dice", "随机骰子"
        value = 6
    elif re.search("计数|计次|点击器|记数|点击.*加一", s):
        kind, title = "counter", "计数器"
        step = re.search("加上?" + numeric, s)
        value = number(step[1]) if step else 1
    elif re.search("倒计时|番茄钟|计时器", s):
        kind, title = "timer", "倒计时"
        duration = re.search(numeric + "(分钟|分|秒)", s)
        value = (
            number(duration[1]) * (1 if duration[2] == "秒" else 60)
            if duration
            else (1500 if "番茄" in s else 60)
        )
    else:
        return None
    param = f'local kind,title,accent,param="{kind}","{title}",{color},{max(1, value)}\n'
    return title, (param + LUA).encode()


LUA = """
local dark,white=0x13232A,0xF2F6EE
local center={width=240,align="center"}
local count=kind=="dice" and 1 or 0
local left,running=param*1000,false
local function draw()
    screen.begin(dark)
    screen.text(title,0,18,accent,center)
    screen.rect(50,55,140,122,accent,{radius=22})
    local hint
    if kind=="dice" then
        for _,pt in ipairs({{1,1},{-1,-1},{1,-1},{-1,1},{1,0},{-1,0},{0,0}}) do
            local x,y=pt[1],pt[2]
            local show=(x==0 and count%2==1) or (y==0 and x~=0 and count==6)
                or (y~=0 and ((x==y and count>=2) or (x~=y and count>=4)))
            if show then screen.circle(120+x*38,116+y*36,9,dark) end
        end
        hint="按空格掷骰子"
    elseif kind=="counter" then
        screen.text("已计数",0,84,dark,center)
        screen.text(tostring(count),0,124,dark,center)
        hint="每次按键 +"..param
    else
        local seconds=math.ceil(left/1000)
        screen.text(string.format("%02d:%02d",seconds//60,seconds%60),0,102,dark,center)
        screen.rect(70,144,100,4,0x537677)
        if left>0 then screen.rect(70,144,math.ceil(left/(param*10)),4,dark) end
        hint=(left<=0 and "时间到 · 按键重来" or running and "按键暂停" or "按键开始")
    end
    screen.text(hint,0,199,white,center)
    screen.present()
end
function on_start() draw() end
function on_button_click(id)
    if kind=="dice" then count=math.random(1,6)
    elseif kind=="counter" then count=count+param
    else
        if left==0 then left=param*1000 end
        running=not running
    end
    draw()
end
function on_tick(dt)
    if not running then return end
    local previous=math.ceil(left/1000)
    left=math.max(0,left-dt)
    if left==0 then running=false end
    if previous~=math.ceil(left/1000) then draw() end
end
function get_state()
    return json.encode({value=count,remaining_ms=left,running=running})
end
"""
