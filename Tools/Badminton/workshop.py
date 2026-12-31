"""Bench equipment and stores along the two side aisles of the test hall.

Each end of a shelf is laid out by hand. Local d increases from the wall
towards the court, y is height above the concrete, z runs along the wall.
"""
from math import cos, sin, pi, tau


def build(g):
    side = 1

    def p(d, y, z):
        return (side * (d - 8), y - .018, z)

    def box(m, d, y, z, a, h, w, bevel=0, tilt=0):
        g.box(m, p(d, y, z), (a, h, w), rot=(0, 0, tilt * side), bevel=bevel)

    def bar(m, u, v, a, b=None):
        g.beam(m, p(*u), p(*v), a, b or a)

    def cyl(m, u, v, r, n=12, end=None):
        g.cyl(m, p(*u), p(*v), r, n, r if end is None else end)

    def tube(m, pts, r, n=7):
        g.tube(m, [p(*v) for v in pts], r, n)

    def disc(m, d, y, z, r, depth, n=16, end=None):
        cyl(m, (d, y, z), (d+depth, y, z), r, n, end)

    def ring(m, d, y, z, r, w, n=28):
        g.torus(m, p(d, y, z), (1, 0, 0), r, w, n, 6)

    def stamp(d, y, z, r):
        # Quartered calibration fiducial, also used on the players' heads.
        disc('cream', d, y, z, r, .004, 32)
        for start in (0, pi):
            for j in range(4):
                q = [p(d+.005, y+.94*r*cos(start+k*pi/16),
                       z+side*.94*r*sin(start+k*pi/16)) for k in (2*j, 2*j+1, 2*j+2)]
                g.quad('black', p(d+.005, y, z), *q)

    def tag(d, y, z, number):
        box('iron', d+.004, y, z, .01, .072, .143)
        box('cream', d+.01, y, z, .004, .056, .128)
        for i, digit in enumerate('%02d' % number):
            bits = (63, 6, 91, 79, 102, 109, 125, 7, 127, 111)[int(digit)]
            for j, (v, u) in enumerate(((2,0),(1,1),(-1,1),(-2,0),(-1,-1),(1,-1),(0,0))):
                if bits & (1 << j):
                    box('black', d+.013, y+v*.009, z-side*(.036*(i-.5)+u*.009),
                        .003, .017 if u else .004, .004 if u else .021)

    def case(d, base, z, w, h, depth, number, mat='olive', target=False):
        """Stamped transport trunk with an overhanging lid, catches and folding grips."""
        y, x = base+h/2, d+depth/2
        seam = base+.74*h
        trim = 'brass' if number % 3 else 'steel'
        box(mat, d, y, z, depth-.012, h-.012, w-.012, .019)
        box('rubber', d, seam, z, depth, .022, w)
        box(mat, d, seam+.13*h, z, depth+.005, .26*h-.014, w+.005, .012)
        box(trim, x+.002, seam+.02, z, .013, .024, w)
        for s in (-1, 1):
            edge = z+s*(w/2-.027)
            for cy in (base+.045, base+h-.045):
                box(trim, d, cy, edge, depth+.02, .09, .056)
                box(trim, x+.008, cy, edge-s*.025, .014, .083, .099)
                disc('iron', x+.014, cy, edge, .009, .007, 7)
            latch = z+s*.321*w
            # Folded lid bands run all the way back to the hinge pins.
            top = base+h
            box(trim,d,top-.004,latch,depth+.008,.014,.037)
            box(trim,x+.005,top-.063*h,latch,.017,.126*h,.037)
            cyl('iron',(d-depth/2,top-.019,latch-.046),
                (d-depth/2,top-.019,latch+.046),.014,8)
            for v in (-1,1):
                t = d+v*(depth/2-.064)
                cyl('iron',(t,top+.003,latch),(t,top+.009,latch),.009,7)
            box('iron', x+.009, seam-.027, latch, .022, .127, .059)
            box(trim, x+.026, seam-.036, latch, .021, .086, .043, .004)
            box('steel', x+.034, seam-.012, latch, .018, .019, .059)
            # Recessed side pull, visible looking down the aisle.
            face = z+s*w/2
            box('iron', d, y, face, .219, .109, .011)
            tube(trim, [(d+t, y+u, face+s*v) for t,u,v in
                        ((-.082,.025,.006),(-.074,-.03,.042),(.074,-.03,.042),(.082,.025,.006))], .009)
        if target:
            stamp(x-.006, base+.393*h, z, min(.205*w, .282*h))
            tag(x+.002, seam+.13*h, z, number)
        else:
            box('iron', x, y-.008, z, .021, .109, .232, .008)
            tube(trim, [(x+.01,y+.02,z-.085),(x+.055,y-.026,z-.085),
                        (x+.055,y-.026,z+.085),(x+.01,y+.02,z+.085)], .012)
            tag(x-.005, base+.164*h, z-w*.185, number)

    def crate(d, base, z, w, h, depth, variant=0):
        """Rough sawn boards, corner cleats, nailheads and diagonal bracing."""
        x, y = d+depth/2, base+h/2
        box('oak', d, y, z, depth-.099, h-.032, w-.04)
        count = max(4, int(w/.152))
        for j in range(count):
            pos = z+w*((j+.5)/count-.5)
            shade = 'oak' if (j*5+variant) % 13 == 2 else 'wood'
            box(shade, x-.055, y, pos, .042, h-.02, w/count-.004)
            box('wood', d, base+h-.012, pos, depth-.056, .024, w/count-.005)
        for s in (-1, 1):
            edge = z+s*(w/2-.037)
            box('wood', x-.016, y, edge, .037, h-.132, .071)
            box('oak' if variant==2 else 'wood', x-.016, y+s*(h/2-.033), z, .037, .066, w)
            for i in (-1, 1):
                disc('iron', x, y+i*(h/2-.037), edge, .008, .006, 6)
                box('wood', d, y+i*(h/2-.043), edge, depth-.073, .077, .072)
            for j in range(4):
                box('wood', d, base+h*(j+.5)/4, z+s*(w/2-.014), depth-.101, h/4-.006, .027)
        if variant != 2:
            k = 1 if variant else -1
            bar('wood', (x-.019,base+.077,z+k*(w/2-.072)),
                (x-.019,base+h-.077,z-k*(w/2-.072)), .056, .039)
        else:
            for a in (-.056,.056):
                box('iron', x-.034, y, z+a, .009, .103, .014)
                for s in (-1, 1):
                    bar('iron', (x-.031,y+.058,z+a),(x-.031,y+.017,z+a+s*.031), .013)

    def tin(d, base, z, r, h, mat):
        cyl(mat, (d,base,z), (d,base+h,z), r, 14)
        for y in (.015,h-.012):
            cyl('steel', (d,base+y-.009,z), (d,base+y+.008,z), r+.006, 14)
        cyl('cream', (d,base+h*.34,z), (d,base+h*.61,z), r+.002, 14)
        box('red' if mat != 'red' else 'navy', d+r+.003, base+.47*h, z, .008, .043, r*.91)

    def rack(start, bays, span, levels, rail='rust'):
        # Deep angle uprights, X bracing, stepped rails and load labels.
        for j in range(bays+1):
            z = start+j*span
            top = levels[-1]+.16
            for x in (.255,1.126):
                box('iron', x, top/2, z, .062, top, .075)
                box('steel', x, .023, z, .149, .046, .138)
            box('steel', 1.155, top/2, z-.027, .023, top, .023)
            for i in range(int(top/.131)):
                box('black', 1.159, .09+i*.131, z+.006, .009, .037, .018)
            for i, y in enumerate(levels):
                box('iron', .698, y-.043, z, .86, .064, .052)
                disc('brass', 1.156, y-.052, z, .014, .013, 6)
                if i:
                    bar('steel', (.26 if i%2 else 1.12, y-.075, z),
                        (1.12 if i%2 else .26,levels[i-1],z), .032)
            if j==bays:
                break
            mid = z+span/2
            for s in (-1, 1):
                bar('iron', (.242,levels[0],mid+s*span*.48),
                    (.242,levels[-1],mid-s*span*.48),.04,.029)
            for i,y in enumerate(levels):
                box('oak', .695, y-.027, mid, .85, .054, span-.063)
                box(rail, 1.11, y-.057, mid, .066, .109, span-.059)
                box('steel', 1.144, y-.009, mid, .014, .012, span-.083)
                if i==2:
                    tag(1.146,y-.057,z+.228,int(abs(z)*10))

    def wheel(d, y, z, r):
        disc('rubber', d-.032,y,z,r,.064,16)
        disc('steel', d+.032,y,z,r*.54,.009,12)
        disc('iron', d+.041,y,z,r*.21,.012,8)

    def controls():
        z = -.67
        for t in (-.71,.71):
            for x in (.44,1.36):
                cyl('iron',(x,0,z+t),(x,.197,z+t),.053,8)
        box('teal',.93,.507,z,1.106,.778,1.699,.033)
        box('steel',1.483,.49,z,.021,.682,1.61)
        for t in (-.539,0,.539):
            box('teal',1.501,.49,z+t,.027,.654,.529,.009)
            box('brass',1.529,.723,z+t,.031,.026,.139)
            for i in range(3):
                box('iron',1.518,.268+.026*i,z+t,.006,.009,.277)
        box('teal',.732,1.308,z,.7,.993,1.686,.024)
        box('teal',.737,2.066,z-.417,.69,.571,.85,.032)
        # Projecting console, with a continuous bank of toggle switches.
        box('teal',1.23,.932,z,.647,.22,1.712,.021,-.26)
        box('cream',1.26,1.045,z,.6,.028,1.663,0,-.26)
        for i in range(11):
            t = z-.72+.144*i
            for row in range(2):
                d = 1.14+row*.228
                h = 1.101-.061*row
                cyl('iron',(d,h-.02,t),(d+.011,h+.023,t),.039,9)
                cyl(('black','red','brass','black','navy')[i%5],(d+.01,h+.019,t),
                    (d+.016,h+.057,t),.025,9)
        # Recessed phosphor CRT and an attenuated sinusoid.
        cz = z+.402
        for mat,d,a,h,w in [('cream',1.084,.081,.653,.782),('iron',1.131,.055,.571,.699),
                             ('black',1.159,.058,.51,.609),('screen',1.187,.027,.457,.554)]:
            box(mat,d,1.485,cz,a,h,w,.012)
        for i in range(-3,4):
            box('teal',1.201,1.485+i*.057,cz,.002,.0026,.523)
            box('teal',1.201,1.485,cz+i*.067,.002,.414,.0026)
        tube('glow', [(1.207,1.485+(.112+.026*cos(i*pi/24))*sin(tau*i/20),cz-.24+i*.008)
                      for i in range(61)],.007,6)
        for i in range(6):
            disc('red' if i==0 else 'iron',1.078,1.14,cz-.267+.107*i,.019,.043,9)
        # Paired pressure gauges, knurled selectors and vintage warning lamps.
        box('cream',1.098,1.739,z-.416,.052,1.106,.744,.012)
        for k in (-1,1):
            t = z-.417+.178*k
            disc('iron',1.117,1.975,t,.157,.064,28)
            ring('brass',1.184,1.975,t,.144,.011)
            disc('cream',1.18,1.975,t,.135,.006,28)
            for i in range(17):
                a = (i-8)*.259
                bar('red' if i<3 else 'black',
                    (1.19,1.975+.12*cos(a),t+.12*sin(a)),
                    (1.19,1.975+.099*cos(a),t+.099*sin(a)),.005)
            bar('black',(1.195,1.952,t),(1.195,2.044,t+.079*k),.009)
            disc('brass',1.194,1.975,t,.018,.009,10)
        box('iron',1.125,2.211,z-.417,.01,.063,.57)
        for i in range(7):
            disc(('red','brass','lamp','black')[i%4],1.131,2.211,z-.64+.074*i,.016,.01,8)
        for i in range(4):
            t = z-.693+.18*i
            for j in range(3):
                y = 1.271+.184*j
                box('steel',1.126,y-.061,t,.008,.012,.094)
                disc('iron',1.127,y,t,.046,.039,12)
                disc(('black','brass','red','black')[(i+j)%4],1.163,y,t,.032,.039,12)
                box('cream',1.204,y+.014,t,.005,.023,.006)
        for i in range(7):
            box('iron',.499+i*.067,1.505,z+.846,.032,.26,.009)
        # Worn stool with flared legs and a circular footrest.
        d,t = 2.194,-.434
        cyl('leather',(d,.706,t),(d,.801,t),.231,24,.221)
        cyl('iron',(d,.67,t),(d,.712,t),.216,24)
        g.torus('steel',p(d,.246,t),(0,1,0),.24,.012,24,6)
        for a in (.42,.42+tau/3,.42+2*tau/3):
            u,v = cos(a),sin(a)
            cyl('iron',(d+.293*u,.014,t+.293*v),(d+.141*u,.681,t+.141*v),.021,9)
            cyl('rubber',(d+.293*u,0,t+.293*v),(d+.293*u,.047,t+.293*v),.027,9)

    def blower():
        # Slatted skid, triangular cradle and hollow rolled sheet-metal drum.
        z,y = 2.603,1.481
        for t in (-1,0,1):
            box('oak',1.977,.087,z+t,1.343,.174,.12)
        for j in range(7):
            box('wood',1.387+.197*j,.201,z,.168,.054,2.446)
        for s in (-1,1):
            box('iron',1.98,.268,z+s*.986,1.275,.075,.109)
            for d in (1.559,2.409):
                bar('steel',(d,.289,z+s*1.118),(d,.948,z+s*.944),.077)
                disc('brass',d+.036,.337,z+s*1.101,.024,.013,8)
        def edge(d,r,a):
            return p(d, y+r*cos(a),z+r*sin(a))
        for i in range(48):
            a,b = i*tau/48,(i+1)*tau/48
            for r,u,v,mat in ((1.129,2.447,1.535,'steel'),(1.107,1.535,2.447,'iron')):
                g.quad(mat,edge(u,r,a),edge(v,r,a),edge(v,r,b),edge(u,r,b))
            if not i%2:
                disc('brass',2.444,y+1.107*cos(a),z+1.107*sin(a),.016,.039,7)
        for d in (1.534,2.452):
            ring('rust',d,y,z,1.119,.043,48)
            ring('steel',d,y,z,1.074,.014,48)
        for i in range(7):
            a = tau*i/7+.14
            # Wide pitched vanes, folded along their span.
            def blade(r,t,b=0):
                return edge(2.06+.39*t+b,r,a+t+.21*r)
            for r,s in ((.182,.608),(.608,1.046)):
                for k in (-1,0):
                    u,v = k*.23,(k+1)*.23
                    corners = [(r,u),(s,u),(s,v),(r,v)]
                    q = [blade(*uv) for uv in corners]
                    back = [blade(*uv,-.016) for uv in corners]
                    g.quad('steel', *q)
                    g.quad('iron', back[0],back[3],back[2],back[1])
                    for j in (0 if k==-1 else 2, 1 if s>1 else 3):
                        n = (j+1)%4
                        g.quad('rust',q[j],back[j],back[n],q[n])
        disc('iron',1.45,y,z,.256,.746,24)
        disc('rust',2.193,y,z,.223,.079,24,.195)
        disc('steel',2.272,y,z,.195,.085,24,.109)
        disc('brass',2.357,y,z,.109,.017,24,.087)
        # Open protective grill lets the blades and their shadows read at a distance.
        for r in (.345,.708,.952):
            ring('iron',2.448,y,z,r,.008,44)
        for j in range(9):
            a = j*tau/9
            g.cyl('iron',edge(2.448,.345,a),edge(2.448,1.076,a),.009,6)
            if j%3==0:
                g.beam('iron',edge(1.643,.18,a),edge(1.643,1.119,a),.069,.043)
        tube('rubber',[(1.53,y,z),(1.368,.818,z-.22),(1.356,.253,z-.66),
                       (1.256,.041,1.013),(1.511,.029,.75),(1.376,.033,.411),
                       (.966,.055,.337),(.935,.719,.136)],.022)

    def spool():
        d,z = 1.394,5.637
        for y in (0,.758):
            cyl('wood',(d,y,z),(d,y+.078,z),.712,36)
            cyl('oak',(d,y+.078,z),(d,y+.084,z),.697,36)
        cyl('rubber',(d,.075,z),(d,.76,z),.551,32)
        cable = [(d+.542*cos(i*tau/28), .112+.002*i, z+.542*sin(i*tau/28)) for i in range(309)]
        tube('rubber',cable,.035,8)
        cyl('iron',(d,.839,z),(d,.853,z),.232,24)
        cyl('black',(d,.852,z),(d,.854,z),.187,24)
        for i in range(8):
            a = i*pi/4
            x,t = d+.364*cos(a),z+.364*sin(a)
            cyl('steel',(x,.838,t),(x,.862,t),.027,6)
        tube('rubber',[(d+.54,.113,z),(2.148,.045,5.273),(2.103,.037,4.841),
                       (1.75,.037,4.494),(1.597,.037,4.246),(1.662,.037,3.984)],.033)

    def service_cart():
        d,z = 1.26,-5.026
        for a in (-1,1):
            for b in (-1,1):
                wheel(d+a*.304,.075,z+b*.499,.075)
                box('iron',d+a*.304,.151,z+b*.499,.074,.112,.082)
        box('red',d,.637,z,.782,.936,1.193,.021)
        box('rubber',d,1.115,z,.79,.032,1.21)
        box('iron',d+.392,.63,z,.011,.833,1.078)
        y = .227
        for j,h in enumerate((.238,.153,.105,.105,.105,.105)):
            f = d+.406+(.134 if j==4 else 0)
            box('red',f-.078,y+h/2,z,.181,h-.009,1.054,.007)
            box('chrome',f+.024,y+h-.034,z,.032,.021,.953)
            y += h
        tube('steel',[(d+v,.992,z+t) for v,t in
                      ((-.273,.58),(-.273,.756),(.273,.756),(.273,.58))],.023)
        tin(1.334,1.131,z-.354,.106,.25,'teal')
        tin(1.148,1.131,z-.137,.079,.205,'ochre')
        box('navy',1.312,1.163,z+.258,.398,.064,.433,.009)
        for i in range(3):
            bar('steel',(1.169,1.21,z+.147+i*.1),(1.456,1.21,z+.171+i*.1),.021,.015)
            disc('red',1.383,1.212,z+.165+i*.1,.021,.098,9)

    def extinguisher(d,z):
        for m,y,h,r,s in (('iron',0,.075,.13,.13),('red',.075,.508,.126,.126),
                          ('red',.583,.074,.126,.057),('brass',.657,.07,.039,.039)):
            cyl(m,(d,y,z),(d,y+h,z),r,18,s)
        cyl('cream',(d,.199,z),(d,.438,z),.128,18)
        box('red',d+.128,.375,z,.006,.039,.105)
        disc('iron',d,.712,z,.041,.071)
        disc('cream',d+.071,.712,z,.032,.004)
        bar('black',(d,.724,z-.021),(d,.778,z+.188),.03,.054)
        bar('red',(d,.754,z-.026),(d,.808,z+.159),.028,.049)
        tube('rubber',[(d,.692,z-.028),(d,.708,z-.169),(d,.616,z-.221),
                       (d,.459,z-.23),(d,.311,z-.181)],.017)
        cyl('black',(d,.314,z-.183),(d,.18,z-.148),.023,10,.04)

    def tyres():
        z = 5.601
        g.object('tyre-stack', 'Stack of tyres')
        for j in range(3):
            d,y,t = .895+.036*j,.124+.248*j,z-.027*j
            cyl('rubber',(d,y-.086,t),(d,y+.086,t),.396,32)
            for s in (-1,1):
                g.torus('rubber',p(d,y+s*.054,t),(0,1,0),.327,.07,32,8)
            cyl('iron',(d,y+.086,t),(d,y+.099,t),.257,28)
            for i in range(18):
                a = i*tau/18
                bar('black',(d+.395*cos(a),y-.052,t+.395*sin(a)),
                    (d+.395*cos(a+.067),y+.052,t+.395*sin(a+.067)),.015,.02)
        g.object('spare-wheel', 'Spare wheel')
        for d in (1.549,1.647):
            ring('rubber',d,.413,z+.24,.333,.08,32)
        disc('steel',1.506,.413,z+.24,.269,.167,32)
        disc('iron',1.671,.413,z+.24,.203,.009,28)
        disc('steel',1.68,.413,z+.24,.109,.044,18,.079)
        for i in range(6):
            a = tau*i/6
            disc('black',1.679,.413+.151*cos(a),z+.24+.151*sin(a),.039,.007,10)
            disc('brass',1.725,.413+.058*cos(a),z+.24+.058*sin(a),.012,.007,6)

    # Left wall. Crates for shipping, pooled test equipment, then the service bay.
    # Keep the contents of each shelf or cart with its supporting frame.
    g.object('left-shipping-rack', 'Left shipping rack')
    rack(-9.13,2,2.48,(.154,1.023,1.815,2.593))
    crate(.69,.154,-8.458,1.074,.721,.814)
    case(.702,.154,-7.297,1.037,.596,.753,28,target=True)
    case(.678,1.023,-8.501,.984,.526,.72,65,'navy')
    crate(.693,1.023,-7.371,1.006,.597,.771,2)
    crate(.681,1.815,-8.516,.944,.583,.692,1)
    case(.755,1.815,-7.311,1.074,.535,.674,18,'teal')
    case(.684,2.593,-8.326,1.139,.508,.72,84,target=True)
    crate(.618,2.593,-7.306,.682,.438,.583,2)
    case(.688,.154,-5.964,1.04,.59,.768,42,'iron')
    crate(.692,.154,-4.798,.956,.691,.743,1)
    case(.681,1.023,-5.933,1.171,.637,.767,12,target=True)
    for t,r,h,m in ((-5.109,.133,.332,'red'),(-4.811,.129,.41,'navy'),(-4.51,.103,.32,'olive')):
        tin(.865,1.023,t,r,h,m)
    for t in (-6.123,-5.408,-4.664):
        crate(.714,1.815,t,.656,.542,.651,2)
    crate(.68,2.593,-5.22,1.003,.52,.738)
    g.object('case-39', 'Transport case 39')
    case(.858,0,-3.387,1.181,.636,.829,39,'olive')
    g.object('case-31', 'Transport case 31')
    case(.799,.636,-3.459,.912,.473,.78,31,'iron',True)
    g.object('console-crate', 'Crate by test console')
    crate(.944,0,-2.236,.892,.856,.804,2)
    g.object('test-console', 'Test console')
    controls()
    g.object('left-service-rack', 'Left service rack')
    rack(1.316,1,2.881,(.125,.978,1.879,2.664))
    crate(.685,.125,2.116,1.303,.722,.796,1)
    case(.711,.125,3.487,1.196,.641,.801,55)
    case(.683,.978,2.104,1.211,.579,.751,7,'navy')
    case(.719,.978,3.535,1.101,.691,.709,92,target=True)
    crate(.683,1.879,1.928,.941,.598,.716)
    case(.731,1.879,3.262,1.532,.569,.713,58,target=True)
    case(.681,2.664,2.347,1.199,.446,.684,53,'olive',True)
    crate(.719,2.664,3.581,.888,.41,.702,2)
    g.object('extractor-fan', 'Extractor fan')
    blower()
    g.object('cable-spool', 'Cable spool')
    spool()
    g.object('case-11', 'Transport case 11')
    case(1.032,0,7.252,1.43,.778,1.066,11,'olive',True)
    g.object('case-16', 'Transport case 16')
    case(.977,.778,7.44,.992,.531,.835,16,'navy')
    g.object('service-crate', 'Service bay crate')
    crate(1.09,0,8.511,.815,.797,.779,1)
    g.object('case-07', 'Transport case 07')
    case(2.121,0,8.092,1.284,.628,.887,7,'iron',True)

    # Opposite aisle. Open sockets and spanners on top of the mobile chest.
    side = -1
    g.object('right-shipping-rack', 'Right shipping rack')
    rack(-8.69,1,2.463,(.151,.932,1.861,2.681),'iron')
    case(.701,.151,-7.997,1.106,.571,.727,22,'teal')
    crate(.69,.151,-6.882,1.02,.61,.74)
    crate(.701,.932,-8.063,.971,.777,.742,1)
    case(.723,.932,-6.947,1.114,.626,.719,62,target=True)
    case(.688,1.861,-7.937,1.23,.624,.703,8,'iron')
    for i,col in enumerate(('olive','red','cream')):
        tin(.844,1.861,-7.12+i*.286,.123,.392-.021*i,col)
    crate(.702,2.681,-7.428,1.38,.447,.748,2)
    g.object('tool-cart', 'Mobile tool chest')
    service_cart()
    g.object('extinguisher', 'Fire extinguisher')
    extinguisher(.735,-4.028)
    tyres()
    g.object('right-service-rack', 'Right service rack')
    rack(6.63,1,2.573,(.136,1.034,1.86,2.62))
    crate(.705,.136,7.395,1.323,.723,.742)
    case(.701,.136,8.637,.942,.538,.731,34)
    case(.702,1.034,7.383,1.251,.68,.714,72,'iron',True)
    crate(.686,1.034,8.576,1.015,.567,.734,1)
    crate(.695,1.86,7.319,1.02,.593,.778,2)
    case(.702,1.86,8.574,1.02,.545,.701,26,'navy')
    case(.672,2.62,8.146,1.245,.463,.722,51)
    g.object('case-74', 'Transport case 74')
    case(1.436,0,9.997,1.321,.847,.921,74,'olive',True)
    for y in (.907,1.022,1.137):
        g.torus('rubber',p(1.474,y,9.992),(0,1,0),.362,.058,30,8)
