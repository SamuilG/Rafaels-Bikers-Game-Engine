"""Retired liquid-fuel engine and its wheeled maintenance cradle. Metres, Y up."""
from math import cos, sin, tau


YAW = .205
C, S = cos(YAW), sin(YAW)
# Downward pitch of the bell relative to the trolley.
H, V = cos(.81), sin(.81)


def cart(x, y, z):
    return -5.36+C*x+S*z, y, -10.62-S*x+C*z


def motor(x, y, station):
    """Station zero is the open lip. Positive stations advance towards the injector."""
    return cart(x, 1.64+H*y+V*station, V*y-H*station)


def radial(station, radius, angle):
    return motor(radius*cos(angle), radius*sin(angle), station)


def bell(g):
    # A continuous hollow shell. The rolled lip faces the floor and the dark
    # return wall runs all the way to the throat, leaving the bore open.
    def lathe(a, b, paint, n=56):
        for i in range(n):
            p, q = tau*i/n, tau*(i+1)/n
            u,v = 5*i/n, 5*(i+1)/n
            uv = [(u,a[0]),(u,b[0]),(v,b[0]),(v,a[0])]
            if a[0] == b[0]:
                uv = [(u,0),(u,.047),(v,.047),(v,0)]
            g.quad(paint, radial(*a, p), radial(*b, p), radial(*b, q), radial(*a, q), uv=uv)

    profile = [(0, .912), (.055, .912), (.30, .880), (.6, .833), (.88, .768),
               (1.12, .695), (1.34, .607), (1.49, .524), (1.61, .448),
               (1.7, .378), (1.77, .356), (1.85, .378), (1.93, .422)]
    for i, (a, b) in enumerate(zip(profile, profile[1:])):
        lathe(a, b, 'steel' if i != 0 else 'iron')
        lathe((b[0], b[1]-.047), (a[0], a[1]-.047), 'iron' if i < 3 else 'black')
    lathe((0,.865), (0,.912), 'chrome')
    axis = S*H, -V, C*H
    for i, (s,r) in enumerate(profile):
        if i in (2, 3, 4, 5, 6, 7, 8, 9):
            g.torus('iron', motor(0,0,s), axis, r+.004, .018, 48, 5)
            g.torus('chrome', motor(0,0,s+.012), axis, r+.014, .008, 48, 5)
        if i in (1, 2, 4):
            g.torus('black', motor(0,0,s), axis, r-.046, .014, 48, 5)
    g.torus('steel', motor(0,0,.019), axis, .917,.035,56,7)
    g.torus('brass', motor(0,0,.064), axis, .916,.011,56,5)
    # Circumferential welds and the longitudinal seams of the rolled panels.
    for j in range(24):
        a = tau*j/24
        if j%6:
            g.tube('steel' if j%2 else 'chrome',
                   [radial(t,r+.002,a) for t,r in profile[1:9]],.0045,4)
    for j in range(12):
        a = tau*j/12
        g.tube('iron', [radial(t,r-.05,a) for t,r in profile[:8]], .009,5)
        if j % 3 == 0:
            # Regenerative cooling supply lines, with raised retaining saddles.
            route = [radial(t,r+.04,a) for t,r in profile[1:-1]]
            g.tube('chrome', route, .027,8)
            for t,r in profile[2:8:2]:
                g.cyl('brass',radial(t,r+.038,a-.07),radial(t,r+.038,a+.07),.018,6)
        for i in (0,1,2):
            p = a + tau*i/36
            g.cyl('iron',radial(-.012,.890,p),radial(.008,.890,p),.012,6)

    def barrel(paint, s, t, r, end=None):
        g.cyl(paint,motor(0,0,s),motor(0,0,t),r,40,end)

    barrel('black',1.84,1.96,.349)
    barrel('steel',1.935,2.14,.425,.512)
    barrel('iron',2.135,2.82,.505)
    barrel('steel',2.19,2.69,.512)
    barrel('iron',2.82,3.085,.578,.485)
    barrel('steel',3.08,3.19,.423,.28)
    barrel('brass',3.18,3.26,.233)
    for s,r in ((1.955,.501),(2.159,.578),(2.785,.671),(3.07,.523)):
        barrel('iron',s-.052,s+.052,r-.016)
        for sign in (-1,1):
            barrel('steel',s+sign*.035-.015,s+sign*.035+.015,r)
        for j in range(16):
            a = tau*j/16
            def p(h):
                return radial(s+h,r-.037,a)
            g.cyl('iron',p(-.078),p(.068),.023,6)
            g.cyl('brass',p(-.085),p(-.049),.034,6)
    # Nested winding and a segmented retaining band around the chamber.
    for i in range(8):
        g.torus('brass' if i in (0,1,7) else 'chrome',motor(0,0,2.23+i*.061),
                axis,.517,.016,32,5)
    for j in range(12):
        a = tau*j/12+.13
        g.cyl('iron',radial(2.16,.554,a),radial(2.76,.586,a),.018,7)


def plumbing(g):
    # Pressuriser bottles on the injector plate, complete with necks and clamps.
    for side in (-1,1):
        def bottle(s):
            return motor(side*.785,.12,s)
        for paint,s,t,r,r2 in (('iron',2.05,2.11,.077,.154),('steel',2.11,2.2,.154,.188),
                               ('steel',2.2,2.77,.188,.188),('steel',2.77,2.86,.188,.119),
                               ('brass',2.86,2.905,.119,.057),('iron',2.9,3,.057,.057)):
            g.cyl(paint,bottle(s),bottle(t),r,16,r2)
        for s in (2.26,2.697):
            g.cyl('iron',bottle(s-.033),bottle(s+.033),.202,16)
            g.beam('iron',bottle(s),motor(.43*side,0,s),.098)
        g.tube('chrome',[bottle(2.99),motor(side*.78,.12,3.14),motor(side*.68,.16,3.22),
                         motor(side*.23,.16,3.22)],.044,9)
        # Two bundles with independent bends at the valve block.
        for j in range(3):
            x = side*(.758+j*.054)
            y = .348+.053*j
            pts = [(x,.17,2.07),(x,y-.07,1.94),(x,y,1.93),(.81*x,y+.079,1.93),
                   (.76*x,y+.106,2.02),(.76*x,y+.106,2.65),(.73*x,y+.134,2.87),
                   (.66*x,y+.204,3.07),(.41*x,y+.255,3.12),(.24*x,.35,3.06)]
            g.tube(('brass','iron','chrome')[j], [motor(*a) for a in pts], .023,8)
        g.tube('rubber',[motor(side*x,y,t) for x,y,t in
                         ((.44,.32,2.1),(.57,.58,2.1),(.63,.67,2.23),(.64,.68,2.57),
                          (.56,.66,2.74),(.24,.62,2.95),(.16,.5,3.04))],.046,10)
        for j in range(4):
            a = (j+.45)*.251
            if side < 0:
                a = tau*.5-a
            g.tube('brass' if j%2==0 else 'steel',
                   [radial(t,r,a+d*side) for t,r,d in
                    ((1.38,.57,0),(1.44,.631,0),(1.57,.642,.065),(1.88,.597,.083),
                     (2.03,.676,.13),(2.1,.709,.195),(2.24,.699,.22),(2.31,.518,.26))],.022,7)
    # Auxiliary turbine with a front-facing bolted inspection cover.
    def pump(s):
        return motor(.74,.544,s)
    for paint,s,t,r in (('iron',2.41,2.9,.22),('steel',2.44,2.511,.26),
                        ('chrome',2.36,2.438,.187),('iron',2.35,2.36,.133),
                        ('brass',2.322,2.351,.068)):
        g.cyl(paint,pump(s),pump(t),r,20)
    for j in range(10):
        a=tau*j/10
        x,y=.74+.222*cos(a),.544+.222*sin(a)
        g.cyl('brass',motor(x,y,2.411),motor(x,y,2.45),.024,6)
    for side in (-1,1):
        # Swaged transfer pipes along the top of the combustion chamber.
        for j in range(2):
            path = [motor(side*x,y+.075*j,s) for x,y,s in
                    ((.26,.44,1.29),(.31,.62,1.33),(.31,.681,1.46),(.28,.697,2.48),
                     (.248,.78,2.59),(.12,.827,2.80),(.12,.791,3.04),(.12,.67,3.145),(.12,.29,3.143))]
            g.tube('chrome' if j==0 else 'iron',path,.031,9)
            g.cyl('brass',path[3],path[4],.046,8)
    g.tube('steel',[pump(2.86),motor(1.04,.54,2.88),motor(1.12,.41,2.85),
                    motor(1.12,.15,2.61),motor(1.03,.12,2.52),motor(.8,.12,2.52)],.063,10)
    # Loop of the high pressure manifold above the injector.
    arc = [motor(.545*cos(tau*j/40),.24+.415*sin(tau*j/40),3.205) for j in range(21)]
    g.tube('steel',[motor(.55,.25,2.75),motor(.55,.25,3.065),*arc,
                    motor(-.55,.25,3.065),motor(-.55,.25,2.75)],.063,12)
    for j in (1,5,10,15,19):
        g.cyl('iron',arc[j-1],arc[j],.083,12)
        g.cyl('brass',arc[j],arc[j+1],.073,12)
    for side in (-1,1):
        # Braided lines run down to quick disconnects on the underframe.
        for j,paint in enumerate(('rubber','iron','brass')):
            x=side*(1.004+j*.074)
            route=[motor(side*.704,.125,2.08),motor(side*.94,.21,1.989),
                   cart(x,3.034,-.925),cart(x,2.86,-.766),cart(x,2.514,-.715),
                   cart(x,1.972,-.834),cart(x,1.442,-.7),cart(x,1.004,-.352),
                   cart(x,.864,-.275),cart(side*.895,.765,-.108),cart(side*.624,.765,.03)]
            g.tube(paint,route,.034-.006*j,8)
            for k in (2,6,8):
                a,b=route[k:k+2]
                g.cyl('brass' if j==0 else 'steel',a,tuple(.76*u+.24*v for u,v in zip(a,b)),.042,8)


def cradle(g):
    def box(paint,x,y,z,w,h,d,b=0):
        g.box(paint,cart(x,y,z),(w,h,d),(0,YAW,0),b)

    # Riveted channel rails with a narrow flange above and below the web.
    for z in (.347,-.6,-1.43,-2.264):
        box('rust',0,.563,z,2.69,.166,.095)
        for y in (.473,.65):
            box('red',0,y,z,2.71,.025,.137)
        if z > 0:
            for j in range(14):
                x = (j-6.5)*.19
                g.cyl('iron',cart(x,.566,.393),cart(x,.566,.42),.021,6)
            box('iron',0,.567,.406,.39,.115,.021)
            box('ochre',0,.567,.420,.34,.075,.012)
    for side in (-1,1):
        x=1.227*side
        box('rust',x,.562,-.974,.182,.19,2.58)
        box('red',x,.667,-.974,.202,.026,2.58)
        for z in (.13,-2.06):
            # Casters with twin fork, tyres, bearing caps and swivel turntable.
            box('iron',x,.45,z,.27,.046,.303,.01)
            g.cyl('steel',cart(x,.378,z),cart(x,.432,z),.109,12)
            g.cyl('rubber',cart(x-.075,.182,z),cart(x+.075,.182,z),.2,20)
            for i in (-1,1):
                g.cyl('iron',cart(x,.182,z),cart(x+i*.085,.182,z),.136,16)
                g.beam('rust',cart(x+.102*i,.16,z),cart(x+.102*i,.409,z-.043),.064,.104)
                g.cyl('steel',cart(x,.182,z),cart(x+i*.15,.182,z),.048,8)
            box('rust',x,.712,z,.287,.06,.32)
        # A-frame pinned at the bearing shaft beneath the upper manifold.
        pin = cart(x,3.116,-1.74)
        for foot in (.252,-2.203):
            g.beam('rust',cart(x,.646,foot),pin,.148,.151)
        g.beam('red',cart(x,.652,-1.74),pin,.15,.15)
        g.beam('rust',cart(x,1.558,-2.034),cart(x,1.558,-.477),.113)
        g.beam('iron',cart(x,.65,-.85),cart(x,1.55,-1.76),.048)
        box('rust',x,3.061,-1.74,.275,.347,.34,.018)
        g.cyl('steel',cart(.35*side,3.116,-1.74),cart(1.417*side,3.116,-1.74),.115,16)
        g.cyl('iron',cart(1.354*side,3.116,-1.74),cart(1.424*side,3.116,-1.74),.155,16)
        g.cyl('brass',cart(1.422*side,3.116,-1.74),cart(1.46*side,3.116,-1.74),.081,8)
        g.beam('iron',cart(x,.67,.195),cart(side*.796,1.472,-.206),.068)
        g.cyl('brass',cart(side*.7,1.472,-.206),cart(side*.948,1.472,-.206),.077,12)
        for y,z in ((.826,.108),(1.545,-.476),(1.55,-1.74),(2.97,-1.74)):
            g.cyl('steel',cart(x,y,z),cart(x+.091*side,y,z),.036,6)
        # Web and flanges on the exposed face of each raking support.
        for i in (-1,1):
            g.beam('red',cart(x+i*.077,.652,.252),cart(x+i*.077,3.116,-1.74),.024,.204)
        for t in (.12,.32,.53,.74,.94):
            y,z=.652+t*2.464,.252-t*1.992
            g.cyl('iron',cart(x+.067*side,y,z),cart(x+.101*side,y,z),.024,6)
        box('rust',x,.878,.061,.211,.283,.042,.009)
        for y in (.791,.947):
            g.cyl('steel',cart(x,y,.079),cart(x,y,.101),.021,6)
        box('iron',side*.62,.748,.076,.341,.184,.236,.013)
        for j in (-1,1):
            sx=side*.62+j*.106
            g.cyl('brass',cart(sx,.761,.172),cart(sx,.761,.244),.046,8)
            g.cyl('steel',cart(sx,.761,.236),cart(sx,.761,.262),.03,10)
            g.tube('rubber',[cart(sx,.76,.26),cart(sx,.726,.313),
                   cart(sx+side*.045,.701,.331),cart(sx+side*.094,.72,.296),
                   cart(sx+side*.244,.812,.172),cart(side*.907,1.36,-.178)],.017,7)
    # Worm gear and hand wheel for tilting the cradle.
    x, y, z = 1.224, 2.397, -1.058
    box('iron',x,y,z,.266,.25,.24,.025)
    g.cyl('steel',cart(x,y,z),cart(x,y,z+.266),.047,12)
    g.torus('red',cart(x,y,z+.236),(S,0,C),.189,.023,24,7)
    for j in range(4):
        a=tau*(j+.3)/4
        g.cyl('iron',cart(x,y,z+.236),cart(x+.188*cos(a),y+.188*sin(a),z+.236),.016,7)
    g.cyl('brass',cart(x,y,z+.259),cart(x,y,z+.291),.043,6)
    g.beam('iron',cart(x,y,z),cart(x,2.42,-1.725),.104)
    for j in range(2):
        # Service hose strapped to the lower crossmember under the bell.
        points = [cart(.594*cos(tau*i/26),.8+.086*sin(tau*i/26),.153+.072*j) for i in range(27)]
        g.tube('iron' if j else 'rubber',points,.033,8)
    for x in (-.31,.31):
        box('rust',x,.77,.203,.067,.221,.109,.005)
    g.beam('iron',cart(-1.24,1.78,-1.74),cart(1.24,.67,-2.2),.067)
    g.beam('rust',cart(1.24,1.78,-1.74),cart(-1.24,.67,-2.2),.067)


def cover(g):
    """Canvas pulled up over the left pressure bottle, sagging between frame and head."""
    # Cross-section control points along the tarp from its skirt to the top seam.
    section = [(-1.68,1.32),(-1.574,2.22),(-1.457,3.23),(-1.31,3.363),
               (-1.16,3.42),(-.99,3.667),(-.78,4.065),(-.60,4.258),
               (-.407,4.425),(-.16,4.50),(-.115,4.438)]
    def pt(i,j):
        k=min(i//4,len(section)-2)
        f=i/4-k
        x,h=(a+(b-a)*f for a,b in zip(section[k],section[k+1]))
        u,v = i/40,j/29
        fold = .059*sin(31*v+4*u) + .026*sin(63*v-7*u) + .017*sin(79*v+11*u)
        front = max(0,v-.48)/.52
        back = max(0,.25-v)*4
        z = -2.33 + v*(2.53-.98*u)+.06*sin(14*u+3*v)+.053*front*sin(23*u)
        x += -.061*sin(6*v)-.25*front**2*u + fold*(1-u)
        h += fold*min(u*2,1) - front**2*(.68+.42*u) - .35*back**2*u
        h += (.081*sin(13*v)+.072*cos(17*v+u))*(1-u) - .17*sin(8*u+2)*front
        return cart(x,h,z)
    rows = [[pt(i,j) for j in range(30)] for i in range(41)]
    for i,(a,b) in enumerate(zip(rows,rows[1:])):
        for j in range(29):
            u,v = j/14, (j+1)/14
            uv = [(u,i/10),(v,i/10),(v,(i+1)/10),(u,(i+1)/10)]
            g.quad('cloth',a[j],a[j+1],b[j+1],b[j],uv=uv)
    for seam in (rows[0],rows[-1],[r[-1] for r in rows],[r[-2] for r in rows]):
        g.tube('leather',seam,.014,5)


def stores(g):
    # Keep the mat stack just clear of the swivelling caster and front rail.
    g.object('mat-stack', 'Stacked mats and jumper cable')
    for i, (paint, yaw) in enumerate((('olive',.07),('cloth',.03),('olive',.115))):
        x,y,z=-3.386+.024*sin(i*5),.144+.324*i,-10.64+.056*cos(i*4)
        def p(a,b,c):
            return x+a*cos(yaw)+c*sin(yaw),y+b,z+c*cos(yaw)-a*sin(yaw)
        g.box(paint,(x,y,z),(.946,.324,1.146),(0,yaw,0),.068 if paint=='cloth' else .016)
        for b in (-.094,.094):
            edge = .406 if paint=='cloth' else .458
            h = edge+.10
            seam = [p(a,b,c) for a,c in ((-edge,.574),(edge,.574),(.474,h),(.474,-h),
                                         (edge,-.574),(-edge,-.574),(-.474,-h),(-.474,h),
                                         (-edge,.574))]
            g.tube('leather',seam,.012,6)
        for a in (-.232,.232):
            for j in (-1,1):
                g.box('leather',p(a+.124*j,0,.577),(.067,.128,.024),(0,yaw,0),.007)
                g.cyl('brass',p(a+.124*j,.03,.585),p(a+.124*j,.03,.6),.014,6)
            g.tube('leather',[p(a+u,v,w) for u,v,w in
                              ((-.124,0,.58),(-.093,-.034,.644),(0,-.054,.65),
                               (.093,-.034,.644),(.124,0,.58))],.021,7)
    # A jumper cable dropped on the top pad. The connector hangs over the side.
    coil=[]
    for i in range(103):
        t = tau*i/28
        coil.append((-3.4+.353*cos(t),1.0+.00291*i+.024*sin(2*t),-10.66+.401*sin(t)))
    coil.extend(((-3.38,1.29,-11.095),(-3.1,1.267,-11.024),(-2.957,1.216,-10.785),
                 (-2.855,1.036,-10.627),(-2.84,.89,-10.529),(-2.828,.718,-10.488)))
    g.tube('rubber',coil,.039,8)
    g.cyl('steel',coil[-2],coil[-1],.055,12)
    g.cyl('brass',coil[-1],(-2.824,.669,-10.475),.035,10)
    # A continuous thick hose coiled by the trolley.
    g.object('coiled-hose', 'Coiled service hose')
    points=[]
    for i in range(137):
        t=i*tau/29
        points.append((-3.57+.564*cos(t),.115+.0065*i+.049*sin(2*t),-12.344+.697*sin(t)))
    points.extend(((-3.185,.979,-12.97),(-2.99,.753,-12.751),
                   (-3.014,.341,-12.51),(-3.084,.09,-12.1),(-3.237,.081,-11.83)))
    g.tube('rubber',points,.081,8)
    g.cyl('brass',points[-2],points[-1],.094,12)
    g.cyl('iron',points[-1],(-3.284,.081,-11.739),.061,12)


def build(g):
    g.object('engine-trolley', 'Engine service trolley')
    cradle(g)
    bell(g)
    plumbing(g)
    cover(g)
    stores(g)
