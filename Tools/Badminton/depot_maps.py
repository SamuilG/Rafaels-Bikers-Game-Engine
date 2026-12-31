"""Deterministic surface scans synthesized for the depot, in glTF texture space.
Run with Python 3, NumPy, OpenCV and Pillow. No network assets are required.
"""
from pathlib import Path
import math
import cv2
import numpy as np
from PIL import Image, ImageDraw, ImageFont

CACHE = Path(__file__).resolve().parents[2]/'Intermediate/Badminton/DepotMaps'
CACHE.mkdir(exist_ok=True,parents=True)
cv2.setNumThreads(4)


def field(w,h,seed):
    rng = np.random.default_rng(seed)
    def noise(n,m=None):
        r = rng.standard_normal((m or max(1,round(n*h/w)),n),dtype=np.float32)
        return cv2.resize(r,(w,h),interpolation=cv2.INTER_CUBIC)
    return rng,noise


def sat(x):
    return np.clip(x,0,1)


def shade(t,col):
    return t[:,:,None]*np.array(col,'f')


def blend(lo,hi,a):
    return lo+(hi-lo)*a[:,:,None]


def jpg(name,a,quality=93):
    a = np.clip(a,0,255).astype(np.uint8)
    if a.ndim==3:
        a = cv2.cvtColor(a,cv2.COLOR_RGB2BGR)
    assert cv2.imwrite(str(CACHE/(name+'.jpg')),a,[cv2.IMWRITE_JPEG_QUALITY,quality])


def pbr(name,r,m,h,wrap=True):
    jpg(name+'-orm',np.stack(np.broadcast_arrays(255.,255*r,255*m),axis=-1),96)
    dx,dy = [np.roll(h,1,i)-np.roll(h,-1,i) for i in (1,0)]
    if not wrap:
        dx[:,[0,-1]]=0
        dy[[0,-1]]=0
    z = 127/np.sqrt(4+dx**2+dy**2)
    jpg(name+'-n',np.stack([127.5+dx*z,127.5-dy*z,127.5+2*z],axis=-1),96)


def scratches(rng,w,h,count):
    mask = np.zeros((h,w),'uint8')
    for _ in range(count):
        p = rng.integers(0,(w,h))
        a = rng.uniform(0,math.tau)
        d = rng.exponential(.019*w)
        q = p+np.array([d*math.sin(a),d*math.cos(a)]).astype(int)
        cv2.line(mask,tuple(p),tuple(q),int(rng.integers(35,245)),1,cv2.LINE_AA)
    return mask.astype('f')/255.


def court():
    w,h = 2048,4096
    rng,noise = field(w,h,902)
    x = (np.arange(w,dtype='f')[None,:]+.5)*8/w-4
    z = (np.arange(h,dtype='f')[:,None]+.5)*16/h-8
    grain = noise(w)
    pebble = noise(1470)
    cloud = .38*noise(8)+.29*noise(25)+.26*noise(70)+.22*noise(165)+.19*noise(440)
    abrasion = np.zeros((h,w),'uint8')
    # Burnished arcs in the split-step lanes and short black sole transfers.
    scuff = abrasion.copy()
    for i in range(3200):
        u,v = rng.normal(0,1.32),rng.normal(rng.choice([-3.5,3.5]),1.69)
        p = (int(w/2+u*256),int(h/2+v*256))
        a = rng.uniform(0,360)
        d = rng.integers(10,66)
        cv2.ellipse(abrasion if i%6 else scuff,p,(int(d),int(d*.53)),a,0,
                    rng.uniform(15,114),int(rng.integers(35,215)),int(rng.choice([1,2,3,5])),cv2.LINE_AA)
    rub = cv2.GaussianBlur(abrasion,(5,5),1).astype('f')/255
    black = cv2.GaussianBlur(scuff,(3,3),.78).astype('f')/255
    edges = np.minimum(4-abs(x),8-abs(z))
    paths = np.exp(-((abs(z)-3.45)/2.1)**2-(x/2.65)**4)
    speck = .78*cloud+.46*noise(630)+.27*pebble+.23*grain
    chip = sat((speck-1.33+.58*np.exp(-edges*3)+.20*paths)*3.0)
    ink = np.zeros((h,w),'f')
    # Same BWF footprint as Court.glb, outer limits include the painted stroke.
    for axis in (3.03,2.57):
        ink += ((abs(abs(x)-axis)<=.020)&(abs(z)<=6.7))
    for axis in (1.98,5.92,6.68):
        ink += ((abs(abs(z)-axis)<=.020)&(abs(x)<=3.05))
    ink += ((abs(x)<=.02)&(abs(z)>=1.98)&(abs(z)<=6.7))
    seam = sat(1.3-np.abs((x+.75)%1.5-.75)*270)
    seam = np.maximum(seam,sat(1.4-abs(z+1.78)*325))
    ink = sat(ink)*sat(.97-.09*grain-.15*cloud-.35*rub-.45*chip)
    gain = (1+.119*cloud+.04*grain+.055*pebble+.082*paths+.038*noise(8,h//2)
            -.16*seam-.24*black+.21*rub+.20*chip-.27*np.exp(-edges*52))
    albedo = shade(gain,(39,89,77))+shade(chip,(101,62,38))+shade(paths,(10,4,1))
    albedo = blend(albedo,shade(gain,(224,217,192)),ink)
    jpg('court',albedo,96)
    rough = sat(.464+.067*cloud+.042*pebble-.091*paths-.135*rub+.14*chip+.08*ink)
    pbr('court',rough,0,.14*pebble+.068*grain-.4*seam-.31*chip+.106*ink+.11*cloud,False)


def masonry():
    w,h = 3584,1792
    rng,noise = field(w,h,541)
    x = np.arange(w,dtype='f')[None,:]/w
    y = np.arange(h,dtype='f')[:,None]/h
    grit = noise(w)
    rough = noise(1450)
    age = .45*noise(11)+.38*noise(28)+.33*noise(59)+.29*noise(144)+.21*noise(330)+.18*noise(900)
    xx = x+.00038*rough+.00045*noise(111)
    yy = y+.00048*noise(184)+.00026*rough
    row = yy*102
    col = xx*61+np.floor(row)*.5
    bricks = rng.uniform(.70,1.24,(102,61)).astype('f')[np.floor(row).astype(int)%102,np.floor(col).astype(int)%61]
    mortar = sat((np.maximum(abs(row%1-.5)/.419,abs(col%1-.5)/.46)-1)*9)
    stain = .22*noise(211,5)+.15*noise(400,10)+.1*noise(933,15)
    # Delamination runs along the brick courses and up from the damp plinth.
    damage = age+.08*grit+.18*stain+.14*mortar+.37*np.exp(-((yy-.64)*12)**2)+.39*yy**3
    chips = sat((damage-.97)*8)
    exposed = sat((damage-1.31)*11)
    dust = (1+.165*age+.05*grit+.05*rough-.19*stain)*(1-.63*np.exp(-13*(1-y))-.68*np.exp(-8*y))
    paint = blend(shade(dust,(172,157,137)),shade(dust,(48,98,99)),sat((yy-.635)*900))
    paint = blend(paint,shade(dust,(118,112,99)),chips)
    brick = blend(shade(dust*bricks,(128,67,45)),shade(dust,(161,143,118)),mortar)
    jpg('wall',blend(paint,brick,exposed),95)
    pbr('wall',.80+.045*age+.035*grit,0,.36*age+.125*rough+.055*grit-.94*chips-exposed*(.8+1.3*mortar),False)


def aggregate():
    n = 2048
    rng,noise = field(n,n,341)
    grit = noise(n)
    grain = noise(1081)
    dust = .4*noise(7)+.37*noise(24)+.33*noise(55)+.24*noise(147)+.20*noise(615)
    x = np.arange(n,dtype='f')/n
    seams = sat(1.4-np.abs((x+.25)% .5-.25)*410)
    seams = np.maximum(seams[None,:],seams[:,None])
    marks = scratches(rng,n,n,450)
    stains = sat((dust-.72)*2.4)
    fleck = sat((.45*grit+.27*grain+.16*dust-.91)*3.2)
    gain = (1+.15*dust+.053*grit+.06*grain-.36*seams-.20*stains-.26*marks-.24*fleck)
    jpg('slab',shade(gain,(127,113,100)))
    pbr('slab',.62+.09*dust+.033*grit-.17*stains,0,.32*dust+.103*grain+.065*grit-.48*marks-1.6*seams-.4*fleck)

ENAMEL = dict(iron=(65,63,59),ochre=(223,137,26),teal=(52,84,79),olive=(83,89,65),
              red=(153,48,26),cream=(180,174,147),navy=(42,58,69),rust=(127,63,35))
METALS = dict(steel=(.76,.74,.71),chrome=(.96,.94,.89),brass=(.94,.56,.19))
PLAIN = dict(black=(.022,.020,.019),white=(.72,.66,.51),rubber=(.015,.014,.013),
             leather=(.26,.092,.037),orange=(.72,.21,.034),screen=(.005,.026,.019),
             glow=(.05,.8,.56),lamp=(1,.78,.49))


def finishes():
    n = 1024
    rng,noise = field(n,n,299)
    x = np.arange(n,dtype='f')[None,:]/n
    y = x.T
    edge = np.minimum(np.minimum(x,1-x),np.minimum(y,1-y))
    age = .39*noise(5)+.31*noise(19)+.26*noise(45)+.24*noise(144)+.19*noise(480)
    grain = noise(n)
    runs = .45*noise(155,5)+.41*noise(420,9)
    scratch = scratches(rng,n,n,600)
    fade = np.exp(-edge*34)
    pit = sat((age+.2*grain+.13*runs+.94*fade+.51*scratch-1.18)*4.85)
    chip = sat((age+.2*grain+.1*runs+1.04*fade+.49*scratch-1.008)*4.6)
    value = 1+.12*age+.037*grain+.084*runs-.16*fade-.12*scratch
    for name,col in ENAMEL.items():
        pigment = blend(shade(value,col),shade(value,(99,82,65)),chip)
        pigment = blend(pigment,shade(value+.093*grain,(78,40,20)),pit)
        jpg(name,pigment,91)
    pbr('enamel',.46+.07*age+.19*pit+.05*runs+.04*grain,.19+.57*chip-.52*pit,
        .055*grain+.08*age-.49*chip-.28*pit-.24*scratch)
    drag = noise(5,910)
    tarnish = sat((age+.09*grain+.30*runs+.5*fade-.78)*3)
    base = shade(.89+.095*age+.049*grain+.057*drag-.27*scratch,(194,189,181))
    jpg('alloy',blend(base,shade(value,(111,72,42)),tarnish))
    pbr('alloy',.38+.078*age+.072*drag+.12*scratch+.34*tarnish,.88-.62*tarnish,
        .048*grain+.048*drag-.32*scratch-.36*tarnish)
    warp = y+.013*noise(4,12)+.004*age
    fibres = .46*noise(9,524)+.30*noise(32,832)+.24*noise(4,123)
    growth = np.sin(warp*318+1.8*fibres)
    knot = sat((fibres-.86)*3)
    jpg('timber',shade(.91+.07*growth+.134*fibres+.078*grain-.24*knot-.34*fade+.102*age,(190,132,77)))
    pbr('timber',.64+.069*grain+.084*fibres,0,.14*fibres+.055*grain-.34*knot-.24*scratch)
    weave = np.sin(x*2*math.pi*333)*np.sin(y*2*math.pi*422)
    jpg('cloth',shade(.96+.125*age+.078*grain+.097*weave-.10*runs,(151,128,93)),95)
    pbr('cloth',.85+.043*age+.06*grain,0,.27*weave+.15*age+.11*grain)
    jpg('patina',shade(.81+.06*grain+.086*age-.11*scratch,(246,239,228)))


def signs():
    # Rasterized enamel lettering and stencil bridges on the rolling doors.
    for code in ('01','02'):
        n = 1536
        image = Image.new('L',(n,n))
        draw = ImageDraw.Draw(image)
        font = ImageFont.truetype('impact.ttf',985)
        draw.text((n/2,n/2-32),code,255,font=font,anchor='mm')
        for x in (.326,.68):
            draw.rectangle((x*n-9,0,x*n+9,n),fill=0)
        rng,noise = field(n,n,734)
        scratch = scratches(rng,n,n,1220)
        wear = .32*noise(36)+.29*noise(118)+.27*noise(425)+.24*noise(n)
        flake = sat((wear+.52*scratch-.78)*4)
        t = np.asarray(image,dtype='f')/255*(1-flake)*.93
        rust = sat((wear+.16*noise(65,5)-.61)*4)
        v = 1+.24*wear+.066*noise(n)+.083*noise(271,8)
        a = blend(shade(v,(49,79,75)),shade(v,(98,57,35)),rust)
        jpg('door'+code,blend(a,shade(v,(223,208,173)),t))
    for name,label in [('store','体育器材室'),('safety','注意吊装  严禁站人')]:
        image = Image.new('RGB',(1280,300),(225,212,179))
        draw = ImageDraw.Draw(image)
        draw.rounded_rectangle((12,12,1268,288),radius=18,outline=(106,42,24),width=8)
        draw.text((640,134),label,(113,31,13),font=ImageFont.truetype('msyhbd.ttc',191 if name=='store' else 124),anchor='mm')
        rng,noise = field(1280,300,543)
        jpg(name,shade(.93+.092*noise(37)+.046*noise(515),(1,1,1))*np.asarray(image))
    n = 512
    image = Image.new('RGB',(n,n),(216,204,166))
    draw = ImageDraw.Draw(image)
    for j in range(60):
        a = math.pi*j/30
        point = lambda r:(256+r*math.sin(a),256-r*math.cos(a))
        draw.line((point(224),point(201 if j%5==0 else 213)),fill=(43,35,31),width=6 if j%5==0 else 3)
        if j%5==0:
            draw.text(point(172),str(j//5 or 12),font=ImageFont.truetype('impact.ttf',59),fill=(43,35,31),anchor='mm')
    jpg('clock',np.asarray(image),97)


def outside():
    # Autumn tree crowns on a distant, backlit cyclorama beyond the light path.
    w,h = 3584,1536
    rng,noise = field(w,h,120)
    sky = np.zeros((h,w,3),'uint8')
    sky[:]=(248,237,206)
    for layer in range(2):
        for x in range(-60,w+201,228):
            y = rng.integers(220,1010)
            base = x+rng.integers(-80,80)
            cv2.line(sky,(x,h),(base,y),(121,82,46),int(rng.integers(7,18)))
            for _ in range(16):
                a,b = base+rng.integers(-174,174),y+rng.integers(-165,328)
                cv2.line(sky,(base,(y+h)//2),(a,b),(143,92,49),4)
                for _ in range(22):
                    p = rng.normal((a,b),(53,46)).astype(int)
                    ink = rng.choice([(189,110,34),(234,162,49),(255,208,83),(130,97,46),
                                      (252,216,138),(181,125,59),(235,192,92)])
                    for q in rng.normal(p,(14,10),size=(21,2)).astype(int):
                        cv2.circle(sky,tuple(q),int(rng.integers(2,8)),tuple(map(int,ink)),-1)
        sky = cv2.GaussianBlur(sky,(9,9),3)
    jpg('outside',sky)


def occlusion(mesh):
    """Project static clutter onto the apron at four contact distances.

    This belongs to the slab only. The playing strip, net, players and shuttle
    retain fully dynamic shadows. No light direction is baked into the maps.
    """
    w,h = 2048,3776
    batches = []
    for (name,_),group in mesh.batches.items():
        if int(name[:2])<10:
            continue
        for rows,ids in group.values():
            pts = np.asarray(rows,dtype='f')[:,:3]
            batches.append(pts[np.asarray(ids).reshape(-1,3)])
    tris = np.concatenate(batches)
    low = tris[:,:,1].min(axis=1)
    pixels = np.round((tris[:,:,(0,2)]+[8.6,14.3])*[w/17.2,h/31.7]).astype('i')
    ambient = np.ones((h,w),'f')
    for height,sigma,weight in ((.045,2.4,.62),(.31,11,.51),(1.,31,.48),(2.65,83,.45)):
        mask = np.zeros((h,w),'uint8')
        for tri in pixels[low<height]:
            cv2.fillConvexPoly(mask,tri,255)
        mask[:40,:]=mask[-40:,:]=255
        mask[:,:25]=mask[:,-25:]=255
        factor = max(1,round(sigma/4))
        blur = cv2.resize(mask,(w//factor,h//factor),interpolation=cv2.INTER_AREA)
        blur = cv2.GaussianBlur(blur,(0,0),sigma/factor)
        ambient *= 1-cv2.resize(blur,(w,h))*(weight/255)
    for kind in ('','-n','-orm'):
        img = cv2.imread(str(CACHE/('slab'+kind+'.jpg')))
        tile = cv2.resize(img,(768,768),interpolation=cv2.INTER_AREA)
        data = np.tile(tile,(5,3,1))[:h,:w]
        if not kind:
            data = np.clip(data*ambient[:,:,None],0,255).astype('uint8')
        if kind=='-orm':
            data[:,:,2]=np.round(ambient*255)
        jpg('apron'+kind,cv2.cvtColor(data,cv2.COLOR_BGR2RGB),95)


def library():
    def file(stem):
        return CACHE/(stem+'.jpg')
    mats = {}
    def surface(name,albedo,channels,tint=(1,1,1),metal=1,rough=1,emit=None):
        mats[name] = (tint,rough,metal,file(albedo) if albedo else None,
                      file(channels+'-orm') if channels else None,file(channels+'-n') if channels else None,emit)
    for key in ('wall','court','slab','cloth'):
        surface(key,key,key)
    surface('slab','apron','apron')
    for key in ENAMEL:
        surface(key,key,'enamel')
    for key,val in METALS.items():
        surface(key,'alloy','alloy',val,rough=.69 if key=='chrome' else 1)
    surface('wood','timber','timber')
    surface('oak','timber','timber',(.46,.43,.4))
    for name,tint in PLAIN.items():
        lit = name in ('lamp','glow')
        surface(name,None if lit else 'patina',None,tint,0,.52 if name!='rubber' else .82,tint if lit else None)
    for name in ('door01','door02','store','safety','clock'):
        surface(name,name,'enamel',metal=.42)
    surface('outside','outside',None,metal=0,emit=(1,.91,.72))
    return mats


if __name__=='__main__':
    for fn in (court,masonry,finishes,aggregate,signs,outside):
        print('Generating',fn.__name__,flush=True)
        fn()
