import os, html

OUT = "/tmp/sb_deck/slides5"
os.makedirs(OUT, exist_ok=True)

def esc(s): return html.escape(s, quote=True)

def rect(x,y,w,h,fill,stroke,txt=None,fs=14,tc="#222",dash=None,rx=6,sw=2,top=False):
    d = f'stroke-dasharray="{dash}"' if dash else ''
    ty = y+22 if top else y+h/2+5
    t = f'<text x="{x+w/2}" y="{ty}" text-anchor="middle" font-size="{fs}" fill="{tc}" font-weight="700">{esc(txt)}</text>' if txt else ''
    return f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{rx}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}" {d}/>{t}'

def txt(x,y,s,fs=13,fill="#222",anchor="start",weight="400"):
    return f'<text x="{x}" y="{y}" font-size="{fs}" fill="{fill}" text-anchor="{anchor}" font-weight="{weight}">{esc(s)}</text>'

def pinbox(x, y, text, color, w=None):
    """Pin chip drawn INSIDE a component frame, centered at (x,y)."""
    w = w or max(34, 6.2*len(text)+14)
    return (f'<rect x="{x-w/2}" y="{y-9}" width="{w}" height="18" rx="9" fill="#ffffff" stroke="{color}" stroke-width="1.6"/>'
            f'<text x="{x}" y="{y+3.5}" text-anchor="middle" font-size="10.5" font-weight="700" fill="{color}">{esc(text)}</text>')

def wire(pts, color, w=2.5):
    p = " ".join(f"{a},{b}" for a,b in pts)
    return f'<polyline points="{p}" fill="none" stroke="{color}" stroke-width="{w}" stroke-linejoin="round" stroke-linecap="round"/>'

def junc(x, y, color):
    return f'<circle cx="{x}" cy="{y}" r="3.5" fill="{color}"/>'

def perf(x,y,w,h):
    dots = []
    dx = x+16
    while dx < x+w-10:
        dy = y+16
        while dy < y+h-10:
            dots.append(f'<circle cx="{dx}" cy="{dy}" r="1.6" fill="#ddd3b4"/>')
            dy += 24
        dx += 24
    return (f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="8" fill="#f8f3e2" stroke="#b8a860" stroke-width="2.5"/>' + "".join(dots))

def ill_svg(inner, w=1100, h=700):
    return f'<div class="ill"><svg viewBox="0 0 {w} {h}" width="100%" height="100%">{inner}</svg></div>'

CSS = '''
* { margin:0; padding:0; box-sizing:border-box; }
body { font-family: -apple-system, "Segoe UI", Arial, sans-serif; background:#888; }
.slide { width:1600px; height:900px; background:#fff; margin:0 auto 24px; display:flex; flex-direction:column; page-break-after:always; position:relative; overflow:hidden; }
.hdr { height:80px; background:#222831; display:flex; align-items:center; padding:0 24px; }
.badge { background:#00aaff; color:#fff; font-size:34px; font-weight:800; width:60px; height:60px; display:flex; align-items:center; justify-content:center; border-radius:8px; margin-right:20px; }
.ttl { color:#fff; font-size:30px; font-weight:700; flex:1; }
.unit { color:#00aaff; font-size:22px; font-weight:700; text-transform:uppercase; letter-spacing:2px; }
.cols { flex:1; display:flex; padding:20px; gap:20px; min-height:0; }
.left { width:340px; display:flex; flex-direction:column; gap:16px; min-height:0; }
.panel { border-radius:10px; padding:14px 18px; font-size:16.5px; line-height:1.5; }
.panel h3 { font-size:17px; margin-bottom:8px; letter-spacing:1px; }
.need { background:#f7f7f7; border:2px solid #666; flex:1; min-height:0; overflow:hidden; } .need h3 { color:#333; }
.done { background:#ececec; border:2px solid #999; max-height:190px; overflow:hidden; } .done h3 { color:#777; }
.instr { background:#e8f0ff; border:2px solid #0066cc; margin-top:14px; } .instr h3 { color:#0066cc; }
.test { background:#eaf7ea; border:2px solid #00aa55; margin-top:14px; } .test h3 { color:#00aa55; }
.right { flex:1; display:flex; flex-direction:column; min-height:0; }
.ill { flex:1; border-radius:10px; border:2px solid #ddd; overflow:hidden; min-height:0; }
@media print { body { background:#fff; } .slide { margin:0; } @page { size:1600px 900px; margin:0; } }
'''

def slide(num, title, unit, need, done, instr, test, svg_ill):
    t = f'<div class="panel test"><h3>MULTIMETER TEST</h3>{test}</div>' if test else ''
    i = f'<div class="panel instr"><h3>INSTRUCTIONS</h3>{instr}</div>' if instr else ''
    return f'''<div class="slide"><div class="hdr"><span class="badge">{num}</span><span class="ttl">{esc(title)}</span><span class="unit">{esc(unit)}</span></div>
<div class="cols"><div class="left"><div class="panel need"><h3>YOU NEED</h3>{need}</div><div class="panel done"><h3>ALREADY DONE</h3>{done}</div></div>
<div class="right">{svg_ill}{i}{t}</div></div></div>'''

# ============ REMOTE STEPS 1-7 ============

def r1_ill():
    s = perf(400,60,660,540)
    s += rect(60,80,220,80,"#ffe9e9","#cc0000","LiPo 3.7V",15,top=True)
    s += rect(60,240,220,70,"#fff3d6","#cc9900","ON/OFF switch",14,top=True)
    s += rect(430,110,220,370,"#e8f0ff","#0066cc","XIAO ESP32-C6",15,top=True)
    s += rect(430,500,560,36,"#ececec","#000000")
    s += txt(520,522,"GND RAIL",13,"#000000","start","700")
    # wires first
    s += wire([(235,115),(320,115),(320,262),(250,262)],"#cc0000")          # BAT+ -> switch IN
    s += wire([(250,292),(360,292),(360,150),(508,150)],"#cc0000")          # switch OUT -> XIAO BAT+
    s += wire([(508,430),(700,430),(700,518)],"#000000")                    # XIAO GND -> GND rail
    s += wire([(235,140),(330,140),(330,560),(880,560),(880,518)],"#000000")# LiPo GND -> GND rail
    # pins inside components
    s += pinbox(235,115,"BAT+","#cc0000",40) + pinbox(235,140,"GND","#000000",40)
    s += pinbox(250,262,"in","#cc0000",40) + pinbox(250,292,"out","#cc0000",40)
    s += pinbox(508,150,"BAT+","#cc0000",40) + pinbox(508,430,"GND","#000000",40)
    s += pinbox(700,518,"GND","#000000",40) + pinbox(880,518,"GND","#000000",40)
    return ill_svg(s)

def r2_ill():
    s = perf(60,60,980,540)
    s += rect(90,110,220,360,"#e8f0ff","#0066cc","XIAO",15,top=True)
    s += rect(560,90,420,32,"#fff0d6","#e69500","3V3 RAIL",13)
    s += rect(700,240,180,90,"#eafbea","#44aa44")
    s += txt(790,232,"100uF 10V",13,"#44aa44","middle","700")
    s += rect(90,500,880,36,"#ececec","#000000","GND RAIL",13)
    s += wire([(250,150),(520,150),(520,106),(560,106)],"#e69500")          # 3V3 pin -> rail
    s += wire([(965,106),(1010,106),(1010,270),(812,270)],"#e69500")        # rail -> cap +
    s += wire([(812,305),(1010,305),(1010,518),(950,518)],"#000000")        # cap - -> GND rail
    s += pinbox(250,150,"3V3","#e69500",40)
    s += pinbox(812,270,"+ leg","#e69500",64) + pinbox(812,305,"- stripe","#44aa44",64)
    s += pinbox(950,518,"GND","#000000",40)
    return ill_svg(s)

def r3_ill():
    s = perf(60,60,420,540)
    s += rect(90,110,220,380,"#e8f0ff","#0066cc","XIAO",15,top=True)
    s += rect(330,110,140,30,"#fff0d6","#e69500","3V3 RAIL",12)
    s += rect(90,520,360,36,"#ececec","#000000","GND RAIL",13)
    s += rect(560,60,240,120,"#e6f7ff","#0099cc","SH1106 OLED 0x3C",13,top=True)
    s += rect(560,300,240,150,"#f3e6ff","#9955bb","PN532 NFC 0x24",13,top=True)
    # I2C buses
    s += wire([(240,190),(520,190),(520,135),(615,135)],"#0066ff")
    s += wire([(520,135),(520,335),(615,335)],"#0066ff")
    s += wire([(240,220),(536,220),(536,160),(615,160)],"#cc9900")
    s += wire([(536,160),(536,365),(615,365)],"#cc9900")
    s += junc(520,135,"#0066ff") + junc(536,160,"#cc9900")
    # power
    s += wire([(625,100),(505,100),(505,125),(470,125)],"#e69500")          # OLED VCC -> 3V3 rail
    s += wire([(625,400),(500,400),(500,125),(470,125)],"#e69500")          # PN532 VCC -> 3V3 rail
    s += wire([(625,430),(490,430),(490,538),(450,538)],"#000000")          # PN532 GND -> GND rail
    s += wire([(745,100),(830,100),(830,538),(450,538)],"#000000")          # OLED GND -> GND rail
    # pins
    s += pinbox(240,190,"D4 SDA","#0066ff",56) + pinbox(240,220,"D5 SCL","#cc9900",56)
    s += pinbox(625,100,"VCC","#e69500",40) + pinbox(745,100,"GND","#000000",40)
    s += pinbox(615,135,"SDA","#0066ff",40) + pinbox(615,160,"SCL","#cc9900",40)
    s += pinbox(625,400,"VCC","#e69500",40) + pinbox(625,430,"GND","#000000",40)
    s += pinbox(615,335,"SDA","#0066ff",40) + pinbox(615,365,"SCL","#cc9900",40)
    s += pinbox(450,538,"GND","#000000",40)
    s += txt(680,478,"PN532 DIP: SEL0=ON SEL1=OFF (I2C mode)",12,"#9955bb","middle","700")
    return ill_svg(s)

def r4_ill():
    s = perf(60,60,420,540)
    s += rect(90,100,220,420,"#e8f0ff","#0066cc","XIAO",15,top=True)
    s += rect(620,80,300,440,"#f0f0f0","#888888","4x3 Keypad (Face 1)",14,top=True)
    rows = [("D2","R1",150,150),("D3","R2",190,190),("D6","R3",230,230),("D7","R4",270,270)]
    cols = [("D8","C1",310,310),("D9","C2",350,350),("D10","C3",390,390)]
    for i,(dp,kp,y1,y2) in enumerate(rows):
        lx = 340+i*30
        s += wire([(285,y1),(lx,y1),(lx,y2),(632,y2)],"#8b5a2b")
    for i,(dp,kp,y1,y2) in enumerate(cols):
        lx = 460+i*30
        s += wire([(285,y1),(lx,y1),(lx,y2),(632,y2)],"#777777")
    for dp,kp,y1,y2 in rows:
        s += pinbox(240,y1,dp,"#8b5a2b") + pinbox(690,y2,kp,"#8b5a2b")
    for dp,kp,y1,y2 in cols:
        s += pinbox(240,y1,dp,"#777777") + pinbox(690,y2,kp,"#777777")
    s += txt(770,560,"Keypad ribbon exits left side, 7 wires",13,"#888","middle","600")
    return ill_svg(s)

def r5_ill():
    s = perf(60,60,460,460)
    s += rect(90,110,220,360,"#e8f0ff","#0066cc","XIAO",15,top=True)
    s += rect(90,420,420,36,"#ececec","#000000","GND RAIL",13)
    s += rect(640,180,220,100,"#ffe9e9","#dd4444","Push button",14,top=True)
    s += wire([(240,160),(560,160),(560,215),(700,215)],"#ee8800")          # D1 -> leg 1
    s += wire([(700,255),(600,255),(600,438),(480,438)],"#000000")          # leg 2 -> GND rail
    s += pinbox(240,160,"D1","#ee8800",40)
    s += pinbox(700,215,"leg 1","#ee8800",48) + pinbox(700,255,"leg 2","#000000",48)
    s += pinbox(480,438,"GND","#000000",40)
    s += txt(750,330,"INPUT_PULLUP: no resistor needed",12.5,"#dd4444","middle","700")
    return ill_svg(s)

def r6_ill():
    s = perf(60,60,760,540)
    s += rect(90,100,220,400,"#e8f0ff","#0066cc","XIAO",15,top=True)
    s += rect(380,100,410,30,"#fff0d6","#e69500","3V3 RAIL",12)
    s += rect(90,500,700,36,"#ececec","#000000","GND RAIL",13)
    s += rect(400,180,120,50,"#ffffff","#444444")
    s += txt(460,172,"1k ohm",13,"#444","middle","700")
    s += rect(580,170,160,150,"#eafbea","#44aa44","2N2222A",14,top=True)
    s += rect(860,380,200,110,"#fff8dc","#d4a017","Coin vibrator",13,top=True)
    s += rect(860,170,200,60,"#ffffff","#cc0000")
    s += txt(960,162,"1N4148 (stripe = cathode)",12,"#cc0000","middle","700")
    s += rect(860,270,200,60,"#ffffff","#444444")
    s += txt(960,262,"100nF film cap",12,"#444","middle","700")
    # wires
    s += wire([(240,150),(340,150),(340,205),(430,205)],"#00aa44")          # D0 -> 1k in
    s += wire([(490,205),(560,205),(560,215),(635,215)],"#00aa44")          # 1k out -> Base
    s += wire([(680,250),(800,250),(800,450),(930,450)],"#444444")          # Collector -> motor(-)
    s += wire([(680,285),(770,285),(770,518),(740,518)],"#000000")          # Emitter -> GND rail
    s += wire([(790,115),(830,115),(830,415),(930,415)],"#e69500")          # 3V3 rail -> motor(+)
    s += wire([(930,190),(840,190),(840,450),(930,450)],"#cc0000")          # diode anode -> motor(-)
    s += wire([(930,215),(848,215),(848,415),(930,415)],"#cc0000")          # diode cathode(stripe) -> motor(+)
    s += wire([(930,290),(836,290),(836,458),(930,458)],"#444444")          # cap a -> motor(-)
    s += wire([(930,315),(852,315),(852,422),(930,422)],"#444444")          # cap b -> motor(+)
    # pins
    s += pinbox(240,150,"D0","#00aa44",40)
    s += pinbox(430,205,"in","#00aa44",40) + pinbox(490,205,"out","#00aa44",40)
    s += pinbox(635,215,"Base","#00aa44",72) + pinbox(680,250,"Collector","#444444",72) + pinbox(680,285,"Emitter","#000000",72)
    s += pinbox(930,415,"motor (+)","#e69500",78) + pinbox(930,450,"motor (-)","#444444",78)
    s += pinbox(930,190,"anode","#cc0000",54) + pinbox(930,215,"stripe","#cc0000",54)
    s += pinbox(930,290,"leg a","#444444",48) + pinbox(930,315,"leg b","#444444",48)
    s += pinbox(740,518,"GND","#000000",40)
    s += txt(660,570,"Diode + film cap both sit ACROSS the two motor terminals",12.5,"#777","middle","600")
    return ill_svg(s)

def remote_full_ill(usb=False):
    s = perf(30,30,640,640)
    s += rect(60,80,180,420,"#e8f0ff","#0066cc","XIAO ESP32-C6",14,top=True)
    s += rect(270,80,360,28,"#fff0d6","#e69500","3V3 RAIL",12)
    s += rect(300,160,80,36,"#ffffff","#444444","1k",12)
    s += rect(300,230,110,110,"#eafbea","#44aa44","2N2222A",13,top=True)
    s += rect(480,160,120,56,"#eafbea","#44aa44")
    s += txt(540,152,"100uF 10V",12,"#44aa44","middle","700")
    s += rect(60,600,560,32,"#ececec","#000000")
    s += txt(80,621,"GND RAIL",12,"#000000","start","700")
    s += rect(720,40,300,70,"#ffe9e9","#cc0000","LiPo 1350mAh",13,top=True)
    s += rect(1060,40,320,60,"#fff3d6","#cc9900","ON/OFF switch",13,top=True)
    s += rect(720,150,300,90,"#e6f7ff","#0099cc","SH1106 OLED (Face 5)",12,top=True)
    s += rect(1060,140,320,110,"#f3e6ff","#9955bb","PN532 NFC (Face 2, foam)",12,top=True)
    s += rect(720,280,300,180,"#f0f0f0","#888888","4x3 Keypad (Face 1)",12,top=True)
    s += rect(1060,290,320,60,"#ffe9e9","#dd4444","Push button (Face 3)",12,top=True)
    s += rect(1060,400,320,90,"#fff8dc","#d4a017","Coin vibrator motor",12,top=True)
    s += rect(1060,510,150,44,"#ffffff","#cc0000")
    s += txt(1135,568,"1N4148 flyback",11,"#cc0000","middle","700")
    s += rect(1230,510,150,44,"#ffffff","#444444")
    s += txt(1305,568,"100nF film cap",11,"#444","middle","700")
    # ---- wires ----
    w = ""
    # battery / switch / BAT+
    w += wire([(1005,60),(1030,60),(1030,60),(1075,60)],"#cc0000")
    w += wire([(1075,85),(1050,85),(1050,112),(660,112),(660,115),(219,115)],"#cc0000")
    # grounds to rail
    w += wire([(1005,90),(1035,90),(1035,660),(500,660),(500,632)],"#000000")
    w += wire([(226,490),(226,595),(310,595),(310,616)],"#000000")
    w += wire([(520,208),(716,208),(716,616),(620,616)],"#000000")
    w += wire([(735,190),(722,190),(722,622),(620,622)],"#000000")
    w += wire([(1075,185),(1052,185),(1052,660),(540,660),(540,632)],"#000000")
    # 3V3
    w += wire([(217,140),(250,140),(250,94),(300,94)],"#e69500")
    w += wire([(520,108),(520,185)],"#e69500")
    w += wire([(735,170),(726,170),(726,110),(630,110)],"#e69500")
    w += wire([(1075,165),(1040,165),(1040,128),(690,128),(690,94),(630,94)],"#e69500")
    w += wire([(1075,420),(1090,420),(1090,100),(630,100)],"#e69500")
    # I2C bus
    w += wire([(217,430),(500,430),(500,210),(735,210)],"#0066ff")
    w += wire([(735,210),(704,210),(704,120),(1040,120),(1040,205),(1075,205)],"#0066ff")
    w += wire([(217,455),(510,455),(510,230),(735,230)],"#cc9900")
    w += wire([(735,230),(710,230),(710,126),(1044,126),(1044,225),(1075,225)],"#cc9900")
    w += junc(735,210,"#0066ff") + junc(735,230,"#cc9900")
    # keypad (bottom-edge pins)
    kp = [("D2","R1",76,470,545,655,300,"#8b5a2b"),("D3","R2",98,490,552,662,325,"#8b5a2b"),
          ("D6","R3",120,470,559,669,350,"#8b5a2b"),("D7","R4",142,490,566,676,375,"#8b5a2b"),
          ("D8","C1",164,470,573,683,400,"#777777"),("D9","C2",186,490,580,690,425,"#777777"),
          ("D10","C3",208,470,587,697,450,"#777777")]
    for dp,kpname,px,py,ly,lx,ky,col in kp:
        w += wire([(px,py),(px,ly),(lx,ly),(lx,ky),(735,ky)],col)
    # button
    w += wire([(217,202),(255,202),(255,530),(630,530),(630,648),(1058,648),(1058,315),(1075,315)],"#ee8800")
    w += wire([(1075,335),(1046,335),(1046,668),(480,668),(480,632)],"#000000")
    # motor driver
    w += wire([(218,172),(285,172),(285,178),(313,178)],"#00aa44")
    w += wire([(347,178),(288,178),(288,278),(316,278)],"#00aa44")
    w += wire([(398,298),(440,298),(440,595),(880,595),(880,460),(1075,460)],"#444444")
    w += wire([(398,320),(434,320),(434,352),(244,352),(244,616)],"#000000")
    # diode + cap across motor
    w += wire([(1100,522),(1100,478),(1082,478),(1082,460),(1075,460)],"#cc0000")
    w += wire([(1170,522),(1170,490),(1094,490),(1094,420),(1075,420)],"#cc0000")
    w += wire([(1270,522),(1270,470),(1086,470),(1086,460),(1075,460)],"#444444")
    w += wire([(1340,522),(1340,482),(1098,482),(1098,420),(1075,420)],"#444444")
    w += junc(1075,420,"#d4a017") + junc(1075,460,"#444444")
    if usb:
        w += rect(2,285,50,30,"#f0f0f0","#666","USB-C",10)
        w += wire([(52,300),(60,300)],"#666666",4)
    s += w
    # ---- pins inside components ----
    s += pinbox(200,115,"BAT+","#cc0000",40) + pinbox(200,140,"3V3","#e69500",40)
    s += pinbox(200,172,"D0","#00aa44",40) + pinbox(200,202,"D1","#ee8800",40)
    s += pinbox(200,430,"D4","#0066ff",40) + pinbox(200,455,"D5","#cc9900",40)
    for dp,kpname,px,py,ly,lx,ky,col in kp:
        s += pinbox(px,py,dp,col)
        s += pinbox(748,ky,kpname,col)
    s += pinbox(220,490,"GND","#000000",40)
    s += pinbox(995,60,"BAT+","#cc0000",40) + pinbox(995,90,"GND","#000000",40)
    s += pinbox(1092,60,"in","#cc0000",40) + pinbox(1092,85,"out","#cc0000",40)
    s += pinbox(748,170,"VCC","#e69500",40) + pinbox(748,190,"GND","#000000",40)
    s += pinbox(748,210,"SDA","#0066ff",40) + pinbox(748,230,"SCL","#cc9900",40)
    s += pinbox(1090,165,"VCC","#e69500",40) + pinbox(1090,185,"GND","#000000",40)
    s += pinbox(1090,205,"SDA","#0066ff",40) + pinbox(1090,225,"SCL","#cc9900",40)
    s += pinbox(1090,315,"leg 1","#ee8800",48) + pinbox(1090,335,"leg 2","#000000",48)
    s += pinbox(1090,420,"motor (+)","#e69500",78) + pinbox(1090,460,"motor (-)","#444444",78)
    s += pinbox(1095,522,"anode","#cc0000",54) + pinbox(1165,522,"stripe","#cc0000",54)
    s += pinbox(1265,522,"a","#444444",40) + pinbox(1335,522,"b","#444444",40)
    s += pinbox(330,178,"1k","#00aa44",40)
    s += pinbox(340,278,"Base","#00aa44",72) + pinbox(365,298,"Collector","#444444",72) + pinbox(365,320,"Emitter","#000000",72)
    s += pinbox(520,185,"+","#e69500",40) + pinbox(520,208,"-","#44aa44",40)
    return ill_svg(s,1400,700)

# ============ CAMERA BOX STEPS 8-14 ============

def c1_ill():
    s = perf(400,60,660,540)
    s += rect(60,80,220,80,"#ffe9e9","#cc0000","LiPo 2000mAh",13,top=True)
    s += rect(60,240,220,70,"#fff3d6","#cc9900","ON/OFF switch",13,top=True)
    s += rect(430,140,220,360,"#e8f0ff","#0066cc","XIAO ESP32-S3",14,top=True)
    s += rect(700,100,280,32,"#ffe0e0","#cc0000")
    s += txt(710,121,"V_BAT_SW RAIL",11,"#cc0000","start","700")
    s += rect(740,220,160,70,"#eafbea","#44aa44")
    s += txt(820,212,"470uF/25V",12,"#44aa44","middle","700")
    s += rect(430,500,540,36,"#ececec","#000000")
    s += txt(520,522,"GND RAIL",13,"#000000","start","700")
    s += wire([(245,105),(320,105),(320,262),(250,262)],"#cc0000")          # BAT+ -> switch in
    s += wire([(250,292),(360,292),(360,116),(700,116)],"#cc0000")          # switch out -> rail
    s += wire([(540,170),(670,170),(670,116),(700,116)],"#cc0000")          # XIAO BAT+ -> rail
    s += wire([(245,140),(330,140),(330,560),(880,560),(880,518)],"#000000")# LiPo GND -> rail
    s += wire([(540,450),(625,450),(625,518)],"#000000")                    # XIAO GND -> rail
    s += wire([(850,116),(850,240),(790,240)],"#cc0000")                    # rail -> cap +
    s += wire([(790,265),(730,265),(730,518)],"#000000")                    # cap - -> GND rail
    s += junc(700,116,"#cc0000")
    s += pinbox(245,105,"BAT+","#cc0000",40) + pinbox(245,140,"GND","#000000",40)
    s += pinbox(250,262,"in","#cc0000",40) + pinbox(250,292,"out","#cc0000",40)
    s += pinbox(540,170,"BAT+","#cc0000",40) + pinbox(540,450,"GND","#000000",40)
    s += pinbox(790,240,"+ leg","#cc0000",64) + pinbox(790,265,"- stripe","#44aa44",64)
    s += pinbox(880,518,"GND","#000000",40) + pinbox(625,518,"GND","#000000",40) + pinbox(730,518,"GND","#000000",40)
    return ill_svg(s)

def c2_ill():
    s = perf(60,60,980,540)
    s += rect(90,110,220,380,"#e8f0ff","#0066cc","XIAO",15,top=True)
    s += rect(560,90,420,32,"#fff0d6","#e69500","3V3 RAIL",13)
    s += wire([(285,150),(520,150),(520,106),(560,106)],"#e69500")
    s += pinbox(250,150,"3V3","#e69500",40)
    s += pinbox(700,106,"tap","#e69500")
    s += txt(560,220,"Feeds OLED, MPU6050, VL53L1X (wired in step 12)",13,"#e69500","start","600")
    return ill_svg(s)

def c3_ill():
    s = perf(60,60,980,540)
    s += rect(90,110,220,380,"#e8f0ff","#0066cc","XIAO",15,top=True)
    s += rect(560,90,420,32,"#ffe0e0","#cc0000","V_BAT_SW RAIL",12)
    s += rect(90,500,880,36,"#ececec","#000000","GND RAIL",13)
    s += rect(560,220,240,150,"#f3e6ff","#9955bb","MAX98357A",15,top=True)
    s += wire([(240,170),(520,170),(520,245),(620,245)],"#9955bb")          # D0 -> BCLK
    s += wire([(240,200),(500,200),(500,272),(620,272)],"#9955bb")          # D1 -> LRC
    s += wire([(240,230),(480,230),(480,299),(620,299)],"#9955bb")          # D2 -> DIN
    s += wire([(620,326),(540,326),(540,106),(560,106)],"#cc0000")          # VIN -> rail
    s += wire([(620,353),(460,353),(460,518)],"#000000")                    # GND -> rail
    s += pinbox(240,170,"D0","#9955bb",40) + pinbox(240,200,"D1","#9955bb",40) + pinbox(240,230,"D2","#9955bb",40)
    s += pinbox(620,245,"BCLK","#9955bb",40) + pinbox(620,272,"LRC","#9955bb",40) + pinbox(620,299,"DIN","#9955bb",40)
    s += pinbox(620,326,"VIN","#cc0000",40) + pinbox(620,353,"GND","#000000",40)
    s += txt(680,420,"SD_MODE: floating = L+R/2 enabled | GAIN: floating = 9dB - add NO resistors",12,"#9955bb","middle","700")
    return ill_svg(s)

def c4_ill():
    s = perf(60,60,980,400)
    s += rect(120,150,260,180,"#f3e6ff","#9955bb","MAX98357A",15,top=True)
    s += rect(640,150,260,160,"#fff3d6","#cc9900","Speaker 2W 8 ohm",13,top=True)
    s += wire([(368,215),(652,215)],"#444444")
    s += wire([(368,275),(652,275)],"#444444")
    s += pinbox(300,215,"SPK+","#444444",40) + pinbox(300,275,"SPK-","#444444",40)
    s += pinbox(720,215,"SPK+","#444444",40) + pinbox(720,275,"SPK-","#444444",40)
    s += txt(530,370,"BTL output: NEVER connect SPK+ or SPK- to GND - a short destroys the amp bridge",13,"#cc0000","middle","700")
    return ill_svg(s)

def c5_ill():
    s = perf(60,60,420,540)
    s += rect(90,110,220,400,"#e8f0ff","#0066cc","XIAO",15,top=True)
    s += rect(330,110,140,30,"#fff0d6","#e69500","3V3 RAIL",12)
    s += rect(90,520,360,36,"#ececec","#000000","GND RAIL",13)
    s += rect(560,60,240,110,"#e6f7ff","#0099cc")
    s += txt(680,52,"SH1106 OLED 0x3C",12,"#0099cc","middle","700")
    s += rect(560,230,240,110,"#eafbea","#44aa44")
    s += txt(680,222,"MPU6050 0x68",12,"#44aa44","middle","700")
    s += rect(560,400,240,110,"#fff8dc","#d4a017")
    s += txt(680,392,"VL53L1X 0x29",12,"#d4a017","middle","700")
    # I2C trunks
    s += wire([(240,190),(520,190),(520,135),(615,135)],"#0066ff")
    s += wire([(520,135),(520,255),(615,255)],"#0066ff")
    s += wire([(520,255),(520,425),(615,425)],"#0066ff")
    s += wire([(240,220),(535,220),(535,160),(615,160)],"#cc9900")
    s += wire([(535,160),(535,280),(615,280)],"#cc9900")
    s += wire([(535,280),(535,450),(615,450)],"#cc9900")
    s += junc(520,135,"#0066ff") + junc(520,255,"#0066ff") + junc(535,160,"#cc9900") + junc(535,280,"#cc9900")
    # VCC
    s += wire([(625,85),(505,85),(505,125),(470,125)],"#e69500")
    s += wire([(625,305),(495,305),(495,125),(470,125)],"#e69500")
    s += wire([(625,475),(485,475),(485,132),(470,132)],"#e69500")
    # GND
    s += wire([(625,110),(512,110),(512,538),(450,538)],"#000000")
    s += wire([(625,330),(505,330),(505,538),(450,538)],"#000000")
    s += wire([(625,500),(515,500),(515,545),(450,545)],"#000000")
    # pins
    s += pinbox(240,190,"D4 SDA","#0066ff",56) + pinbox(240,220,"D5 SCL","#cc9900",56)
    s += pinbox(625,85,"VCC","#e69500",40) + pinbox(625,110,"GND","#000000",40)
    s += pinbox(615,135,"SDA","#0066ff",40) + pinbox(615,160,"SCL","#cc9900",40)
    s += pinbox(625,305,"VCC","#e69500",40) + pinbox(625,330,"GND","#000000",40)
    s += pinbox(615,255,"SDA","#0066ff",40) + pinbox(615,280,"SCL","#cc9900",40)
    s += pinbox(625,475,"VCC","#e69500",40) + pinbox(625,500,"GND","#000000",40)
    s += pinbox(615,425,"SDA","#0066ff",40) + pinbox(615,450,"SCL","#cc9900",40)
    s += txt(680,575,"MPU6050 has 2.2k pull-ups built in (marked 222) - add NO external resistors",12,"#44aa44","middle","700")
    return ill_svg(s)

def c6_ill():
    s = perf(60,60,980,540)
    s += rect(90,110,220,380,"#e8f0ff","#0066cc","XIAO",15,top=True)
    s += rect(560,90,420,32,"#ffe0e0","#cc0000","V_BAT_SW RAIL",12)
    s += rect(90,500,880,36,"#ececec","#000000","GND RAIL",13)
    s += rect(560,200,260,160,"#ffe6f3","#ff4499","WS2812B 12-LED ring",13,top=True)
    s += wire([(240,200),(520,200),(520,240),(640,240)],"#ff4499")          # D3 -> DIN
    s += wire([(640,280),(545,280),(545,106),(560,106)],"#cc0000")          # VCC -> rail
    s += wire([(640,320),(530,320),(530,518)],"#000000")                    # GND -> rail
    s += pinbox(240,200,"D3","#ff4499",40)
    s += pinbox(640,240,"DIN","#ff4499",40) + pinbox(640,280,"VCC","#cc0000",40) + pinbox(640,320,"GND","#000000",40)
    s += txt(690,410,"DIN wired DIRECT from D3 - NO resistor (ignore the 330 ohm suggestion)",12.5,"#ff4499","middle","700")
    s += txt(690,435,"Flicker under 20% battery = intentional low-battery warning",12,"#777","middle","600")
    return ill_svg(s)

def c7_ill():
    s = perf(60,60,460,460)
    s += rect(90,110,220,360,"#e8f0ff","#0066cc","XIAO",15,top=True)
    s += rect(90,420,420,36,"#ececec","#000000","GND RAIL",13)
    s += rect(640,180,220,100,"#ffe9e9","#dd4444","Push button",14,top=True)
    s += wire([(240,160),(560,160),(560,215),(700,215)],"#ee8800")
    s += wire([(700,255),(600,255),(600,438),(480,438)],"#000000")
    s += pinbox(240,160,"D7","#ee8800",40)
    s += pinbox(700,215,"leg 1","#ee8800",48) + pinbox(700,255,"leg 2","#000000",48)
    s += pinbox(480,438,"GND","#000000",40)
    s += txt(750,330,"INPUT_PULLUP: no resistor needed",12.5,"#dd4444","middle","700")
    return ill_svg(s)

def c8_ill():
    s = rect(140,60,460,560,"#f5f5f5","#888888","XIAO Sense board (factory-fitted)",13,"#444",top=True)
    s += rect(180,110,170,120,"#e8f0ff","#0066cc","OV5640 camera",12,top=True)
    s += rect(400,140,120,60,"#ececec","#666666","B2B connector",11)
    s += rect(180,300,160,90,"#eafbea","#44aa44","microSD slot",12,top=True)
    s += rect(400,300,140,80,"#fff3d6","#cc9900","PDM mic",12,top=True)
    s += rect(180,450,360,120,"#ffffff","#cc0000","D8 / D9 / D10 pads - KEEP EMPTY",12,"#cc0000")
    s += rect(700,60,380,300,"#eaf7ea","#00aa55","microSD prep",13,top=True)
    # ribbon + internal connections
    s += wire([(350,170),(400,170)],"#e69500",8)
    s += wire([(301,340),(360,340),(360,250),(460,250),(460,200)],"#44aa44")
    s += pinbox(265,190,"camera","#0066cc") + pinbox(460,170,"ribbon 21mm","#e69500")
    s += pinbox(260,340,"CS = GPIO21","#44aa44")
    s += pinbox(470,320,"CLK GPIO42","#cc9900",76) + pinbox(470,350,"DAT GPIO41","#cc9900",76)
    s += pinbox(280,490,"D8", "#cc0000") + pinbox(360,490,"D9","#cc0000",40) + pinbox(440,490,"D10","#cc0000",40)
    s += txt(725,115,"Format card FAT32",13,"#222","start","600")
    s += txt(725,150,"Create folders:",13,"#222","start","400")
    s += txt(725,172,"/models  /audio  /shots  /logs",13,"#222","start","400")
    s += txt(725,207,"Firmware: SD.begin(21)",13,"#222","start","400")
    s += txt(725,242,"Init: mic (I2S0) BEFORE amp (I2S1)",13,"#222","start","400")
    s += txt(725,277,"D8/D9/D10 = internal MicroSD bus",12.5,"#cc0000","start","700")
    s += txt(725,300,"never wire them externally",12.5,"#cc0000","start","700")
    s += txt(360,600,"Camera ribbon and Sense board are factory-fitted - no soldering on this step",12.5,"#777","middle","600")
    return ill_svg(s)

def camera_full_ill(usb=False):
    s = perf(30,30,700,640)
    s += rect(60,90,200,420,"#e8f0ff","#0066cc")
    s += txt(160,505,"XIAO ESP32-S3 Sense",12,"#0066cc","middle","700")
    s += rect(300,70,200,30,"#ffe0e0","#cc0000","V_BAT_SW RAIL",11)
    s += rect(300,120,200,28,"#fff0d6","#e69500","3V3 RAIL",11)
    s += rect(320,200,140,110,"#f3e6ff","#9955bb")
    s += txt(390,192,"MAX98357A",12,"#9955bb","middle","700")
    s += rect(520,180,140,60,"#eafbea","#44aa44")
    s += txt(590,172,"470uF/25V",11,"#44aa44","middle","700")
    s += rect(60,600,640,32,"#ececec","#000000")
    s += txt(80,621,"GND RAIL",12,"#000000","start","700")
    s += rect(760,40,280,70,"#ffe9e9","#cc0000","LiPo 2000mAh",12,top=True)
    s += rect(1080,40,290,60,"#fff3d6","#cc9900","ON/OFF switch",12,top=True)
    s += rect(760,145,280,100,"#eafbea","#44aa44","MPU6050 0x68",12,top=True)
    s += rect(760,275,280,90,"#fff8dc","#d4a017","VL53L1X 0x29",12,top=True)
    s += rect(760,405,280,90,"#e6f7ff","#0099cc","SH1106 OLED 0x3C",12,top=True)
    s += rect(1080,140,290,90,"#fff3d6","#cc9900","Speaker 2W 8 ohm",12,top=True)
    s += rect(1080,270,290,110,"#ffe6f3","#ff4499","WS2812B ring",12,top=True)
    s += rect(1080,420,290,60,"#ffe9e9","#dd4444","Push button",12,top=True)
    w = ""
    # power chain
    w += wire([(1020,60),(1060,60),(1098,60)],"#cc0000")
    w += wire([(1098,85),(1055,85),(1055,130),(500,130),(500,85)],"#cc0000")
    w += wire([(241,110),(270,110),(270,85),(300,85)],"#cc0000")
    w += wire([(1020,90),(1045,90),(1045,650),(400,650),(400,632)],"#000000")
    w += wire([(241,480),(241,560),(300,560),(300,616)],"#000000")
    w += wire([(239,140),(262,140),(262,134),(300,134)],"#e69500")
    w += junc(500,85,"#cc0000")
    # bulk cap
    w += wire([(500,85),(560,85),(560,200)],"#cc0000")
    w += wire([(560,225),(490,225),(490,560),(440,560),(440,616)],"#000000")
    # amp
    w += wire([(241,180),(300,180),(300,220),(348,220)],"#9955bb")
    w += wire([(241,205),(292,205),(292,245),(348,245)],"#9955bb")
    w += wire([(241,230),(284,230),(284,270),(348,270)],"#9955bb")
    w += wire([(340,295),(295,295),(295,100),(310,100)],"#cc0000")
    w += wire([(390,212),(390,616)],"#000000")
    w += wire([(448,240),(728,240),(728,24),(1072,24),(1072,170),(1095,170)],"#444444")
    w += wire([(448,280),(742,280),(742,32),(1076,32),(1076,200),(1095,200)],"#444444")
    # ring
    w += wire([(241,265),(256,265),(256,660),(1064,660),(1064,300),(1098,300)],"#ff4499")
    w += wire([(1098,330),(1066,330),(1066,130),(1055,130)],"#cc0000")
    w += junc(1055,130,"#cc0000")
    w += wire([(1098,360),(1040,360),(1040,650),(420,650),(420,632)],"#000000")
    # button
    w += wire([(241,370),(250,370),(250,668),(1056,668),(1056,445),(1095,445)],"#ee8800")
    w += wire([(1095,465),(1030,465),(1030,676),(460,676),(460,632)],"#000000")
    # I2C bus
    w += wire([(241,300),(268,300),(268,340),(690,340),(690,165),(800,165)],"#0066ff")
    w += wire([(690,292),(800,292)],"#0066ff") + wire([(690,425),(800,425)],"#0066ff")
    w += wire([(241,330),(280,330),(280,352),(702,352),(702,190),(800,190)],"#cc9900")
    w += wire([(702,315),(800,315)],"#cc9900") + wire([(702,448),(800,448)],"#cc9900")
    w += wire([(690,165),(690,425)],"#0066ff") + wire([(702,190),(702,448)],"#cc9900")
    w += junc(690,340,"#0066ff") + junc(702,352,"#cc9900")
    # VCC trunk from 3V3 rail
    w += wire([(500,134),(752,134),(752,215),(800,215)],"#e69500")
    w += wire([(752,215),(752,338),(800,338)],"#e69500")
    w += wire([(800,471),(770,471),(770,630),(510,630),(510,134),(500,134)],"#e69500")
    w += junc(500,134,"#e69500") + junc(752,215,"#e69500")
    # GND trunk
    w += wire([(800,238),(736,238),(736,640),(460,640),(460,632)],"#000000")
    w += wire([(800,358),(736,358)],"#000000") + wire([(800,494),(736,494)],"#000000")
    w += junc(736,358,"#000000") + junc(736,494,"#000000")
    if usb:
        w += rect(2,285,50,30,"#f0f0f0","#666","USB-C",10)
        w += wire([(52,300),(60,300)],"#666666",4)
    s += w
    # pins
    s += pinbox(222,110,"BAT+","#cc0000",40) + pinbox(210,140,"3V3","#e69500",40)
    s += pinbox(222,180,"D0","#9955bb",40) + pinbox(210,205,"D1","#9955bb",40) + pinbox(210,230,"D2","#9955bb",40)
    s += pinbox(222,265,"D3","#ff4499",40) + pinbox(210,300,"D4","#0066ff",40) + pinbox(210,330,"D5","#cc9900",40)
    s += pinbox(222,370,"D7","#ee8800",40) + pinbox(210,480,"GND","#000000",40)
    s += pinbox(365,220,"BCLK","#9955bb",40) + pinbox(365,245,"LRC","#9955bb",40) + pinbox(365,270,"DIN","#9955bb",40)
    s += pinbox(360,295,"VIN","#cc0000",40) + pinbox(390,212,"GND","#000000",40)
    s += pinbox(426,240,"SPK+","#444444",40) + pinbox(426,280,"SPK-","#444444",40)
    s += pinbox(560,200,"+","#cc0000",40) + pinbox(560,225,"-","#44aa44",40)
    s += pinbox(1000,60,"BAT+","#cc0000",40) + pinbox(1000,90,"GND","#000000",40)
    s += pinbox(1115,60,"in","#cc0000",40) + pinbox(1115,85,"out","#cc0000",40)
    s += pinbox(800,165,"SDA","#0066ff",40) + pinbox(800,190,"SCL","#cc9900",40)
    s += pinbox(800,215,"VCC","#e69500",40) + pinbox(800,238,"GND","#000000",40)
    s += pinbox(800,292,"SDA","#0066ff",40) + pinbox(800,315,"SCL","#cc9900",40)
    s += pinbox(800,338,"VCC","#e69500",40) + pinbox(800,358,"GND","#000000",40)
    s += pinbox(800,425,"SDA","#0066ff",40) + pinbox(800,448,"SCL","#cc9900",40)
    s += pinbox(800,471,"VCC","#e69500",40) + pinbox(800,494,"GND","#000000",40)
    s += pinbox(1115,170,"SPK+","#444444",40) + pinbox(1115,200,"SPK-","#444444",40)
    s += pinbox(1115,300,"DIN","#ff4499",40) + pinbox(1115,330,"VCC","#cc0000",40) + pinbox(1115,360,"GND","#000000",40)
    s += pinbox(1115,445,"leg 1","#ee8800",48) + pinbox(1115,465,"leg 2","#000000",48)
    return ill_svg(s,1400,700)

# ============ STEPS DATA ============

steps = [
 (1,"REMOTE - Power foundation",
  "LiPo 1350mAh battery<br>ON/OFF switch (Face 3)<br>XIAO ESP32-C6<br>perfboard 40x60mm<br><b>Cables: 4</b> (2 red, 2 black)",
  "Nothing yet - this is the first step.",
  "Solder the battery red wire to the switch input, the switch output to XIAO BAT+, and both black grounds to the GND rail on the perfboard.",
  "<b>Test 0</b> LiPo polarity: red = +3.5 to +4.2V, black = GND. Reverse kills the XIAO instantly.<br><b>Test 1</b> BAT+ vs GND: greater than 10k ohm (no beep).<br><b>Test 4</b> Switch: OL when OFF, beep when ON.", r1_ill),
 (2,"REMOTE - 3V3 rail + bulk cap",
  "100uF electrolytic (stripe = GND)<br>perfboard from step 1<br><b>Cables: 3</b> (2 orange, 1 black)",
  "Step 1: battery, switch, BAT+, GND rail.",
  "Wire the XIAO 3V3 pin to the new 3V3 rail, then connect the 100uF cap between the rail (+ leg) and GND (stripe leg).",
  "<b>Test 2</b> 3V3 vs GND: greater than 1k ohm.<br><b>Test 3</b> BAT+ vs 3V3: greater than 1k ohm (no bridge between rails).", r2_ill),
 (3,"REMOTE - I2C bus (OLED + PN532)",
  "SH1106 OLED (Face 5)<br>PN532 NFC (Face 2)<br>2-3mm foam spacer for PN532<br><b>Cables: 8</b> (2 blue, 2 yellow, 2 red, 2 black)",
  "Steps 1-2: power rails.",
  "Wire SDA (blue) and SCL (yellow) as a shared bus from D4/D5 to both modules, then give each module 3V3 and GND. Set PN532 DIP SEL0=ON, SEL1=OFF before mounting.",
  "<b>Test 9</b> Visual: PN532 DIP switches SEL0=ON, SEL1=OFF before mounting.", r3_ill),
 (4,"REMOTE - Keypad 4x3 matrix",
  "4x3 membrane keypad (Face 1, rotated 90 deg)<br><b>Cables: 7</b> (4 brown rows, 3 gray cols)",
  "Steps 1-3: power rails, I2C bus.",
  "Connect rows R1-R4 to D2, D3, D6, D7 (brown) and columns C1-C3 to D8, D9, D10 (gray). Ribbon exits the left side.",
  "<b>Test 8</b> Press each of 12 keys: continuity between that key's row pin and column pin only, tested at the keypad connector.", r4_ill),
 (5,"REMOTE - Push button",
  "Momentary push button (Face 3)<br><b>Cables: 2</b> (1 orange, 1 black)",
  "Steps 1-4: rails, I2C, keypad.",
  "Wire leg 1 to D1 (orange) and leg 2 to the GND rail (black). The internal INPUT_PULLUP holds D1 high until pressed.",
  "No resistor needed - INPUT_PULLUP is internal. Press = 0V on D1.", r5_ill),
 (6,"REMOTE - Motor driver cluster",
  "2N2222A transistor (verify E-B-C pinout)<br>1k ohm resistor (base)<br>1N4148 flyback diode<br>100nF film cap<br>coin vibrator motor<br><b>Cables: 5</b> (2 green, 1 orange, 2 black)",
  "Steps 1-5: rails, I2C, keypad, button.",
  "D0 drives the base through the 1k resistor. Collector goes to motor(-), emitter to GND. Motor(+) goes to the 3V3 rail - NEVER BAT+. Solder the diode (stripe to motor+) and the film cap across the motor terminals.",
  "<b>Test 5</b> Q1 pinout: diode mode 0.6-0.7V Base(+) to Emitter(-) and Base(+) to Collector(-).<br><b>Test 6</b> Flyback diode: ~0.6V one direction, OL other. Disconnect one motor lead first.<br><b>Test 7</b> D0 pad to base: ~1.0k ohm.", r6_ill),
 (7,"REMOTE - FIRST POWER-ON (Stage 1A firmware)",
  "Battery connected, switch ON<br>laptop + <b>1 USB-C cable</b><br>32GB microSD NOT needed for Remote",
  "Steps 1-6: complete Remote build (all cables shown).",
  "Connect USB-C to the laptop with the battery connected and switch ON, then flash Stage1A_Remote_C6_Diag.ino. The full wiring above is your reference for this step.",
  "<b>POWER-ON</b> Double haptic buzz on boot = motor driver OK. OLED shows REM 00:00 = I2C OK. Press 12 keys = each shows on OLED + buzz. Tap NFC card = UID + longer buzz.", None),
 (8,"CAMERA BOX - Power foundation",
  "LiPo 2000mAh battery<br>ON/OFF switch (Face 4)<br>470uF/25V bulk cap (stripe = GND)<br>XIAO ESP32-S3 Sense<br>perfboard 40x60mm<br><b>Cables: 7</b> (4 red, 3 black)",
  "Remote complete.",
  "Build the V_BAT_SW rail: battery red to switch, switch out to the rail. Feed XIAO BAT+ from the rail, solder the 470uF cap across rail (+ leg) and GND (stripe leg), and land all grounds on the GND rail.",
  "<b>Test 0</b> LiPo polarity first.<br><b>Test 1</b> V_BAT_SW vs GND: greater than 10k ohm (cap may briefly read low then rise - normal).<br><b>Test 3</b> Switch: OL OFF, beep ON.", c1_ill),
 (9,"CAMERA BOX - 3V3 rail",
  "perfboard from step 8<br><b>Cables: 1</b> (1 orange)",
  "Step 8: camera power foundation.",
  "Wire the XIAO 3V3 pin to a new 3V3 rail. This rail feeds the OLED, MPU6050 and VL53L1X in step 12.",
  "<b>Test 2</b> 3V3 vs GND: greater than 1k ohm.<br><b>Test 3</b> V_BAT_SW vs 3V3: greater than 1k ohm.", c2_ill),
 (10,"CAMERA BOX - MAX98357A I2S amplifier",
  "MAX98357A amp module<br><b>Cables: 5</b> (3 purple, 1 red, 1 black)",
  "Steps 8-9: power rails.",
  "Wire D0/D1/D2 (purple) to BCLK/LRC/DIN, VIN to the V_BAT_SW rail (red), GND to the GND rail (black). Leave SD_MODE and GAIN unconnected - do NOT add resistors.",
  "No test yet (speaker next step). SD_MODE and GAIN stay unconnected - do NOT add resistors.", c3_ill),
 (11,"CAMERA BOX - Speaker BTL",
  "2W 8 ohm speaker (Face 3)<br><b>Cables: 2</b> (speaker pair)",
  "Steps 8-10: rails, amp.",
  "Wire SPK+ to SPK+ and SPK- to SPK-. This is a bridge-tied load: neither terminal ever touches GND.",
  "<b>Test 4</b> Speaker terminals: 7-8.5 ohm across SPK+/SPK-.<br>Each SPK terminal to GND: OL (open). A short here destroys the amp bridge.", c4_ill),
 (12,"CAMERA BOX - I2C bus (OLED + MPU6050 + VL53L1X)",
  "SH1106 OLED (Face 5)<br>MPU6050 IMU<br>VL53L1X ToF (Face 1)<br><b>Cables: 12</b> (3 blue, 3 yellow, 3 red, 3 black)",
  "Steps 8-11: rails, amp, speaker.",
  "Run the shared SDA (blue) and SCL (yellow) bus from D4/D5 to all three modules, then give each module 3V3 and GND. The MPU6050 already has 2.2k pull-ups on board - add NO external resistors.",
  "<b>Test 6</b> D4 to 3V3 and D5 to 3V3: 1.1k to 2.2k ohm (MPU6050 pull-ups; other modules may parallel-lower it). Below 1k = too many pull-ups, above 10k = check MPU6050 connection.", c5_ill),
 (13,"CAMERA BOX - WS2812B 12-LED ring",
  "WS2812B ring (Face 1, around camera)<br><b>Cables: 3</b> (1 pink, 1 red, 1 black)",
  "Steps 8-12: rails, amp, speaker, I2C.",
  "Wire DIN directly from D3 (pink, NO resistor), VCC to the V_BAT_SW rail (red), GND to the GND rail (black).",
  "No external pull-up on DIN. V2 spec says direct - do not add the 330 ohm some AI models suggested.", c6_ill),
 (14,"CAMERA BOX - Push button",
  "Momentary push button (Face 4)<br><b>Cables: 2</b> (1 orange, 1 black)",
  "Steps 8-13: rails, amp, speaker, I2C, ring.",
  "Wire leg 1 to D7 (orange) and leg 2 to the GND rail (black). INPUT_PULLUP holds D7 high until pressed.",
  "INPUT_PULLUP - no resistor.", c7_ill),
 (15,"CAMERA BOX - Internal Sense board + MicroSD",
  "32GB microSD FAT32<br>NO soldering - Sense board is factory-fitted<br>keep D8/D9/D10 pads EMPTY<br><b>Cables: 0</b> (camera ribbon is factory-fitted)",
  "Steps 8-14: all external wiring complete.",
  "Insert the FAT32 microSD (folders /models /audio /shots /logs). Verify the camera ribbon is seated in the B2B connector. Do not solder anything to D8/D9/D10 - they are the internal MicroSD bus.",
  "<b>Test 5</b> D8, D9, D10 vs any adjacent pin or GND: OL on all - no solder bridges.", c8_ill),
 (16,"CAMERA BOX - FIRST POWER-ON (Stage 1B) + ESP-NOW link",
  "Battery connected, switch ON<br>laptop + <b>1 USB-C cable</b><br>Remote powered on nearby",
  "Steps 8-15: complete Camera Box build (all cables shown).",
  "Connect USB-C with the battery connected and switch ON, then flash Stage1B_Camera_S3_Diag.ino (OPI PSRAM enabled in Arduino settings). Power the Remote nearby to verify the ESP-NOW link.",
  "<b>POWER-ON</b> 12-LED rainbow = ring OK. Two-tone chime = amp + speaker OK. OLED top bar CAM:Y SD:Y IMU:Y ToF:Y = all sensors OK. Press D7 = photo + mic record + playback.", None),
]

remote_summary = """<b>POWER</b><br>LiPo+ to switch in, switch out to BAT+<br>LiPo- + XIAO GND to GND rail<br>XIAO 3V3 to 3V3 rail, rail to 100uF +<br><br><b>I2C</b> D4 SDA + D5 SCL to OLED + PN532<br><br><b>KEYPAD</b> R1-R4 = D2, D3, D6, D7<br>C1-C3 = D8, D9, D10<br><br><b>BUTTON</b> D1 + GND<br><br><b>MOTOR</b> D0 to 1k to Base, Collector to motor(-), Emitter to GND, motor(+) to 3V3, diode + 100nF across motor"""

camera_summary = """<b>POWER</b><br>LiPo+ to switch, switch out to V_BAT_SW rail<br>Rail feeds BAT+, amp VIN, ring VCC, 470uF +<br>XIAO 3V3 to 3V3 rail (OLED, MPU, ToF)<br><br><b>AUDIO</b> D0/D1/D2 = BCLK/LRC/DIN<br>SPK+/- to speaker (never to GND)<br><br><b>I2C</b> D4 SDA + D5 SCL to OLED + MPU6050 + VL53L1X<br><br><b>RING</b> D3 DIN direct, VCC to V_BAT_SW<br><br><b>BUTTON</b> D7 + GND<br><br><b>INTERNAL</b> SD = GPIO21, mic = GPIO42/41, D8-D10 reserved"""

cover = '''<div class="slide" style="background:#222831; display:flex; flex-direction:column; align-items:center; justify-content:center;">
<div style="color:#00aaff; font-size:26px; font-weight:700; letter-spacing:6px; margin-bottom:30px;">SMART BILLIARDS PLATFORM</div>
<div style="color:#fff; font-size:64px; font-weight:800; margin-bottom:16px;">Assembly Instructions</div>
<div style="color:#aaa; font-size:28px;">Step-by-step build for both units - every cable shown, tests included</div>
<div style="display:flex; gap:40px; margin-top:60px;">
<div style="background:#e8f0ff; border:3px solid #0066cc; border-radius:16px; padding:30px 50px; color:#0066cc; font-size:32px; font-weight:800;">STEPS 1-7<br><span style="font-size:20px;">Wireless Remote (XIAO ESP32-C6)</span></div>
<div style="background:#ffe9e9; border:3px solid #cc0000; border-radius:16px; padding:30px 50px; color:#cc0000; font-size:32px; font-weight:800;">STEPS 8-16<br><span style="font-size:20px;">Camera Box (XIAO ESP32-S3 Sense)</span></div>
</div>
<div style="color:#666; font-size:18px; margin-top:50px;">Pin labels sit inside each component - cables run pin box to pin box</div>
</div>'''

parts = [cover]
for num, title, need, done, instr, test, ill in steps:
    unit = "REMOTE" if title.startswith("REMOTE") else "CAMERA BOX"
    if num == 7:
        parts.append(slide(num, title, unit, need, done, instr, test, remote_full_ill(usb=True)))
    elif num == 16:
        parts.append(slide(num, title, unit, need, done, instr, test, camera_full_ill(usb=True)))
    else:
        parts.append(slide(num, title, unit, need, done, instr, test, ill()))
    if num == 7:
        parts.append(slide("R+","REMOTE COMPLETE - connection summary","REMOTE",remote_summary,"Steps 1-6: complete Remote build.","Use this full wiring map to double-check every cable before moving to the Camera Box.", None, remote_full_ill()))
    if num == 16:
        parts.append(slide("C+","CAMERA BOX COMPLETE - connection summary","CAMERA BOX",camera_summary,"Steps 8-16: complete Camera Box build.","Use this full wiring map to double-check every cable. Both units are now done.", None, camera_full_ill()))

deck_html = f'<!DOCTYPE html><html><head><meta charset="UTF-8"><style>{CSS}</style></head><body>{"".join(parts)}</body></html>'
with open(f"{OUT}/deck.html", "w") as f: f.write(deck_html)
print("deck.html written:", len(deck_html), "bytes,", len(parts), "slides")
