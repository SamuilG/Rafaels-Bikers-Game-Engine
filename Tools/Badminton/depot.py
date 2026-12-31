"""Build the stand-alone singles venue. Run depot_maps.py before rebuilding."""
from math import sin, cos, pi, tau
from pathlib import Path
from random import Random
from depot_mesh import Mesh
from depot_maps import library, occlusion
import workshop
import turbine
import equipment

ROOT = Path(__file__).resolve().parents[2]
PACKAGE = ROOT/'Projects/Badminton/Badminton.steer'
SPAN = 3.9
BAYS = [-14+i*SPAN for i in range(9)]


def ground(g):
    g.section = '01 | Regulation vinyl'
    g.object('court', 'Court and edge tape', (0,0,0))
    g.quad('court',(-4,0,8),(4,0,8),(4,0,-8),(-4,0,-8))
    g.box('rubber',(0,-.010,0),(8,.017,16))
    rng = Random(917)
    for s in (-1,1):
        for k in range(-7,8,2):
            g.box('cloth',(4*s,.0009,k+.17),(.134,.0015,.26),(0,rng.uniform(-.08,.08),0))
        for k in (-3.35,-1.88,-.4,1.7,3.59):
            g.box('cloth',(k,.0009,8*s),(.28,.0015,.13),(0,rng.uniform(-.12,.12),0))
    g.section = '02 | Workshop slab'
    g.object('slab', 'Concrete floor')
    g.quad('slab',(-8.6,-.018,17.4),(8.6,-.018,17.4),(8.6,-.018,-14.3),(-8.6,-.018,-14.3))
    for side,x in enumerate((-4.87,4.87)):
        for i,z in enumerate((-11.,-6.3,-1.7,3.7,9.3,13.)):
            number = 6*side + i + 1
            g.object(f'drain-{number:02}', f'Drain {number:02}', (x,-.015,z))
            g.box('iron',(x,-.015,z),(.28,.005,.71))
            for i in range(14):
                g.box('steel',(x,-.011,z-.32+i*.049),(.24,.006,.024))
    for s in (-1,1):
        edge = 'West' if s < 0 else 'East'
        g.object(f'line-{edge}', f'{edge} safety line')
        for i in range(13):
            g.box('ochre',(4.78*s,-.0155,-11+i*2.05),(.067,.004,1.22))


def walls(g):
    g.section = '03 | Limewash and red brick'
    for s,z in ((1,-14),(-1,17.2)):
        end = 'Far' if s == 1 else 'Near'
        g.object(f'wall-{end}', f'{end} end wall')
        g.quad('wall',(-8.4*s,-.02,z),(8.4*s,-.02,z),(8.4*s,8.75,z),(-8.4*s,8.75,z))
        g.face('iron',[(-8.4*s,8.75,z),(8.4*s,8.75,z),(0,11.32,z)])
        for x in (-7.85,-4.38,4.88,7.96):
            g.box('iron',(x,4.35,z+.12*s),(.23,8.75,.21))
            g.box('rust',(x,4.33,z+.24*s),(.31,8.7,.036))
    def side(x,z0,z1,b,t):
        a,c = (z1,z0) if x<0 else (z0,z1)
        g.quad('wall',(x,b,a),(x,b,c),(x,t,c),(x,t,a),
               uv=[(z/16.8,1-y/8.75) for z,y in ((a,b),(c,b),(c,t),(a,t))])
    g.object('wall-east', 'East wall')
    side(8.4,-14,17.2,-.02,8.75)
    g.object('wall-west', 'West wall')
    side(-8.4,-14,17.2,-.02,3.32)
    side(-8.4,-14,17.2,7.67,8.75)
    for z in BAYS:
        side(-8.4,z-.29,z+.29,3.32,7.67)
    for s in (-1,1):
        edge = 'West' if s < 0 else 'East'
        g.object(f'skirting-{edge}', f'{edge} skirting')
        g.box('iron',(8.33*s,.14,1.6),(.17,.32,31.2))
        for i,z in enumerate(BAYS,1):
            g.object(f'post-{edge}-{i}', f'{edge} column {i}', (8.26*s,-.018,z))
            g.box('iron',(8.26*s,4.34,z),(.26,8.75,.18))
            for x in (8.1,8.38):
                g.box('steel',(s*x,4.34,z),(.043,8.75,.33))
            for h in (.3,3.04,7.96):
                g.box('iron',(8.065*s,h,z),(.05,.50,.41))
                for dz in (-.133,.133):
                    for dy in (-.17,.17):
                        g.cyl('steel',(8.02*s,h+dy,z+dz),(8.05*s,h+dy,z+dz),.033,6)
            g.beam('iron',(8.15*s,7.51,z),(6.71*s,8.91,z),.18,.21)

    g.section = '04 | North lights'
    # Real open lights and solid glazing bars cast the moving shadows.
    for i,z0 in enumerate(BAYS[:-1],1):
        z = z0+SPAN/2
        g.object(f'window-{i}', f'Window {i}', (-8.32,5.505,z))
        g.box('iron',(-8.285,3.28,z),(.39,.14,3.52))
        for dy in (3.36,7.64):
            g.box('rust',(-8.31,dy,z),(.24,.134,3.5))
        for i in range(6):
            a = z-1.635+i*.654
            g.box('iron',(-8.32,5.505,a),(.133,4.31,.096 if i in (0,5) else .046))
            g.box('rust',(-8.244,5.505,a),(.022,4.31,.023))
        for i in range(1,5):
            h = 3.36+i*.856
            g.box('iron',(-8.321,h,z),(.13,.085 if i==3 else .053,3.31))
            g.box('rust',(-8.25,h,z),(.024,.023,3.31))
        for dz in (-.9,0,.9):
            g.box('steel',(-8.25,3.19,z+dz),(.22,.19,.073))
    g.section = '05 | Poplars beyond the yard'
    g.quad('outside',(-38,-5,87),(-38,-5,-110),(-38,21.6,-110),(-38,21.6,87),
           uv=[(0,1),(4,1),(4,0),(0,0)])


def roof(g):
    g.section = '06 | Riveted roof trusses'
    for s in (-1,1):
        edge = 'West' if s < 0 else 'East'
        g.object(f'roof-{edge}', f'{edge} roof')
        g.box('iron',(4.26*s,10.,1.6),(9.08,.12,31.6),(0,0,-s*.297))
        for j in range(1,22):
            x = j*.393
            g.box('steel' if j%4==0 else 'iron',(s*x,11.236-x*.306,1.6),
                  (.10,.128 if j%4==0 else .06,31.3),(0,0,-s*.297))
    for i,z in enumerate(BAYS,1):
        g.object(f'truss-{i}', f'Truss {i}', (0,9.7,z))
        # Leave clearance over the raised broadcast camera at the near end.
        bottom = 8.26 if z<9 else 9.88
        half = 8.12 if z<9 else 4.2
        g.box('iron',(0,bottom,z),(2*half,.17,.135))
        for s in (-1,1):
            g.box('steel',(4.16*s,9.77,z),(8.86,.245,.19),(0,0,-s*.297))
            last = (0,bottom,z)
            for j in range(1,9):
                x = j*half/8
                y = 10.99-.305*x if j%2 else bottom
                g.beam('iron',last,(s*x,y,z),.097,.098)
                if j%2:
                    g.box('iron',(s*x,(y+bottom)*.5,z),(.049,y-bottom,.071))
                for dz in (-.08,.08):
                    g.box('rust',(s*x,y,z+dz),(.24,.24,.028))
                last = (s*x,y,z)
        g.cyl('iron',(0,11.14,z),(0,bottom,z),.056,10)
    for s in (-1,1):
        edge = 'West' if s < 0 else 'East'
        g.object(f'rail-{edge}', f'{edge} crane rail')
        g.box('iron',(7.81*s,6.89,1.6),(.36,.38,31.3))
        g.box('steel',(7.81*s,7.10,1.6),(.49,.07,31.3))
        for z in BAYS:
            g.beam('iron',(8.19*s,6.01,z),(7.58*s,6.76,z),.13,.19)
    g.section = '07 | Enamel reflectors'
    for row,z in enumerate((-11.36,-4.25,2.79,9.36,15.1)):
        for col,x in enumerate((-4.74,4.74)):
            y = 6.28 if z<9 else 7.44
            number = 2*row+col+1
            g.object(f'lamp-{number:02}', f'Lamp {number:02}', (x,y,z))
            g.cyl('rubber',(x,y,z),(x,9.92,z),.015,8)
            g.cyl('iron',(x,y,z),(x,y+.22,z),.101,20)
            g.cyl('navy',(x,y-.239,z),(x,y,z),.389,32,.123)
            g.torus('steel',(x,y-.248,z),(0,1,0),.386,.024,32)
            g.cyl('lamp',(x,y-.258,z),(x,y-.243,z),.362,32)
            g.ball('lamp',(x,y-.268,z),.081,12)

def crane(g):
    g.section = '08 | Five tonne traveller'
    b = g.box
    z = -8.56
    for dz in (-.51,.51):
        q = z+dz
        b('ochre',(0,6.84,q),(15.93,.73,.195),bevel=.021)
        for y in (6.47,7.23):
            b('ochre',(0,y,q),(16.11,.087,.37),bevel=.012)
        for j in range(-11,12):
            x = j*.68
            b('ochre',(x,6.85,q+.134),(.048,.71,.10))
            for y in (6.572,7.105):
                for u in (-.083,.083):
                    g.cyl('iron',(x+u,y,q+.09),(x+u,y,q+.125),.023,6)
    for s in (-1,1):
        b('iron',(s*7.72,7.32,z),(.52,.34,2.11))
        for dz in (-.84,.84):
            g.cyl('rust',(s*7.51,7.31,z+dz),(s*7.97,7.31,z+dz),.197,16)
    for y in (7.53,7.88):
        g.cyl('ochre',(-7.66,y,z+.625),(7.66,y,z+.625),.03,10)
    for j in range(-6,7):
        g.cyl('ochre',(1.25*j,7.23,z+.625),(1.25*j,7.9,z+.625),.036,10)
    # Festooned conductor cable.
    for i in range(7):
        line = [(-7.36+(i+j/18)*.91,6.48-(.50+.09*i)*sin(j*pi/18),z+.11) for j in range(19)]
        g.tube('rubber',line,.027)
    for x,h in ((-3.15,1.01),(-3.49,1.64)):
        for i in range(int(h/.085)):
            g.torus('steel',(x,6.415-i*.085,z+.49),((i+1)%2,0,i%2),.057,.013,10,5)
    g.section = '09 | Sheaves and hook'
    x = -.74
    b('iron',(x,7.43,z),(1.58,.34,1.38))
    b('ochre',(x,7.21,z+.73),(1.40,.64,.25),bevel=.035)
    b('rust',(x,6.87,z+.56),(.94,.74,.27),bevel=.025)
    for s in (-1,1):
        q = x+s*.43
        g.cyl('steel',(q,7.29,z+.81),(q,7.29,z+.97),.19,24)
        g.cyl('iron',(q,7.29,z+.98),(q,7.29,z+1.02),.11,12)
        g.cyl('brass',(q,7.29,z+1.02),(q,7.29,z+1.044),.068,6)
        for dz in (.33,.53):
            g.cyl('rubber',(x+s*.223,5.52,z+dz),(x+s*.223,7.26,z+dz),.023,10)
    g.cyl('steel',(x,5.47,z+.235),(x,5.47,z+.685),.242,24)
    b('ochre',(x,5.465,z+.708),(.603,.54,.114),bevel=.045)
    for off in (-.68,-.33,.02,.37,.72):
        lo,hi = max(-.25,-.29-off),min(.25,.29-off)
        if hi<=lo:
            continue
        u = min(.09,hi-lo)
        g.quad('iron',*( (x+off+dy+dx,5.465+dy,z+.766)
                         for dy,dx in ((lo,0),(lo,u),(hi-u,u),(hi-u,0)) ))
    for dx in (-.243,.243):
        for dy in (-.202,.202):
            g.cyl('steel',(x+dx,5.465+dy,z+.75),(x+dx,5.465+dy,z+.80),.029,8)
    g.cyl('steel',(x,4.98,z+.446),(x,5.29,z+.446),.082,18)
    g.torus('brass',(x,5.105,z+.446),(0,1,0),.093,.027)
    arc = [(x+.194*cos(a),4.786+.194*sin(a),z+.446) for a in (pi*.47+i*.179 for i in range(30))]
    g.tube('iron',arc,.068,12)
    g.cyl('steel',arc[-1],(x+.092,4.987,z+.446),.071,12,.009)


def utilities(g):
    g.section = '10 | Rolling fire doors'
    b = g.box
    for s,z in ((1,-13.96),(-1,17.16)):
        cx = 1.01*s
        end = 'Far' if s == 1 else 'Near'
        g.object(f'door-{end}', f'{end} fire door', (cx,0,z))
        for d in (-1,1):
            x = cx+1.64*s*d
            b('teal',(x,2.545,z+.11*s),(3.27,5.10,.20),bevel=.023)
            b('iron',(cx+3.36*d*s,2.60,z+.15*s),(.15,5.28,.33))
            for j in range(9):
                b('iron',(x+(j-4)*.402,2.55,z+.216*s),(.021,5.05,.012))
            for y in (.17,1.79,4.51,5.01):
                b('steel',(x,y,z+.24*s),(3.23,.081,.058))
            for u in (-1,1):
                b('iron',(x+u*1.574,2.55,z+.26*s),(.092,5.04,.056))
            if d<0:
                for u in (-1,1):
                    g.beam('steel',(x+1.5*u,1.82,z+.277*s),(x-1.5*u,4.45,z+.277*s),.081,.063)
            else:
                t = z+.271*s
                g.quad('door02' if s==1 else 'door01',(x-1.28*s,1.875,t),(x+1.28*s,1.875,t),
                       (x+1.28*s,4.435,t),(x-1.28*s,4.435,t))
            for y in (.30,1.68,4.66):
                for j in range(9):
                    dx = x+(j-4)*.376
                    g.cyl('rust',(dx,y,z+.22*s),(dx,y,z+.259*s),.026,8)
            xx = cx+.17*s*d
            g.tube('steel',[(xx,y,z+dz*s) for y,dz in ((1.19,.195),(1.19,.378),(.82,.378),(.82,.195))],.023)
        b('iron',(cx,5.23,z+.22*s),(7.69,.2,.265))
        b('rust',(cx,5.31,z+.38*s),(7.81,.062,.046))
        for dx in (-2.83,-.47,.47,2.83):
            g.cyl('steel',(cx+dx,5.27,z+.30*s),(cx+dx,5.27,z+.44*s),.117,16)
            b('iron',(cx+dx,5.12,z+.456*s),(.115,.4,.058))
    g.section = '11 | Heating mains'
    for z in (-13.56,16.77):
        end = 'Far' if z < 0 else 'Near'
        g.object(f'main-{end}', f'{end} heating main')
        for y in (5.86,6.14):
            g.cyl('steel',(-8.1,y,z),(8.1,y,z),.085,12)
            for j in range(-5,6):
                g.cyl('rust',(j*1.5-.04,y,z),(j*1.5+.04,y,z),.118,12)
        for x in (4.95,5.26):
            g.cyl('iron',(x,-.01,z),(x,6.24,z),.101,16)
            for y in (.2,2.05,3.3,5.71):
                g.cyl('steel',(x,y,z),(x,y+.079,z),.156,16)
    for i,(x,y) in enumerate(((-8.01,3.125),(8.06,5.77),(8.06,5.98),(8.05,6.31)),1):
        g.object(f'pipe-{i}', f'Pipe {i}')
        g.cyl('steel',(x,y,-13.77),(x,y,17.),.063,12)
        for j in range(-7,9):
            g.cyl('rust',(x,y,j*1.91),(x,y,j*1.91+.124),.088,14)
    g.object('ladder', 'Access ladder')
    for s in (-1,1):
        b('ochre',(4.52+s*.325,2.05,-12.81),(.068,4.25,.087),(-.25,0,0))
    for i in range(13):
        b('ochre',(4.52,.245+i*.3,-12.326-i*.0766),(.67,.057,.081))
    g.section = '12 | Stores and time clock'
    for z in (-5.2,6.7):
        label = 'Stores' if z<0 else 'Safety'
        g.object(f'sign-{label}', f'{label} sign')
        x = 8.04
        b('rust',(x,3.53,z),(.12,.808,3.07),bevel=.015)
        g.quad('store' if z<0 else 'safety',(7.971,3.18,z-1.48),(7.971,3.18,z+1.48),
               (7.971,3.88,z+1.48),(7.971,3.88,z-1.48))
    x,y,z = 7.98,4.64,-4.8
    g.object('clock', 'Wall clock', (x,y,z))
    g.cyl('iron',(x,y,z),(8.28,y,z),.57,48)
    g.torus('brass',(x-.024,y,z),(1,0,0),.528,.043,48)
    pts = [(x-.02,y+.517*sin(i*tau/48),z+.517*cos(i*tau/48)) for i in range(48)]
    g.face('clock',pts,[((p[2]-z)/1.034+.5,.5-(p[1]-y)/1.034) for p in pts],
           indices=[j for i in range(2,48) for j in (0,i-1,i)])
    for a,r in ((1.88,.249),(-.56,.396)):
        g.beam('black',(x-.052,y,z),(x-.052,y+r*sin(a),z+r*cos(a)),.034,.026)

def dust_cover(g):
    """A mobile inspection stand between the bench and the rear shelves."""
    g.section = '16 | Canvas and swing-out castors'
    x,z = -5.97,-4.17
    g.object('inspection-stand', 'Covered inspection stand', (x,-.018,z))
    for dx in (-.515,.515):
        for dz in (-.61,.61):
            g.cyl('iron',(x+dx-.053,.094,z+dz),(x+dx+.053,.094,z+dz),.108,16)
            g.cyl('brass',(x+dx-.061,.094,z+dz),(x+dx+.061,.094,z+dz),.045,12)
            g.box('steel',(x+dx,.184,z+dz),(.049,.154,.123))
    g.box('rust',(x,.252,z),(1.34,.145,1.59),bevel=.015)
    g.box('teal',(x,.586,z),(1.02,.56,1.215),bevel=.038)
    g.box('iron',(x-.067,1.31,z),(.457,1.04,.57),bevel=.024)
    for side in (-1,1):
        g.cyl('steel',(x+side*.432,.295,z),(x+side*.432,1.12,z),.041,10)
    for j in range(4):
        g.box('black',(x+.51,.452+j*.084,z+.037),(.017,.044,.73))
    for dy in (.47,.78):
        g.box('brass',(x,dy,z+.607),(.647,.053,.032))
    for side in (-1,1):
        g.torus('brass',(x+side*.319,.647,z+.617),(0,0,1),.082,.012)
    # Rounded square cross-sections. Bias folds downwards with gravity and
    # gather the corners to vary the length of the tucked hem.
    def drape(a,t):
        def corner(v):
            return abs(v)**.61*(1 if v>=0 else -1)
        c,s = corner(cos(a)),corner(sin(a))
        excess = .06*sin(11*a+2*t)+.034*cos(19*a-3*t)+.021*sin(28*a+.32*cos(5*a))
        fold = excess*(.45+.7*t)+.018*sin(16*t+a*9)
        y = 2.42-.131*s-.20*c*c-1.42*t+.135*sin(3*a+t)*t+.086*sin(6*a+8*t)*t
        return (x+c*(.315+.39*t+fold)-.105*(1-t),y,z+s*(.418+.42*t+fold))
    n = 112
    rings = []
    for i in range(5):
        u = (i+1)/6
        ring = []
        for j in range(n):
            a = j*tau/n
            px,y,pz = drape(a,0)
            ring.append((x-.105+u*(px-x+.105),2.56+(y-2.56)*u*u+.011*cos(a*9)*u,z+u*(pz-z)))
        rings.append(ring)
    rings.extend([drape(j*tau/n,i/24) for j in range(n)] for i in range(25))
    for i,(a,b) in enumerate(zip(rings,rings[1:])):
        for j in range(n):
            k=(j+1)%n
            g.quad('cloth',a[j],a[k],b[k],b[j],uv=[(j/56,i/29),((j+1)/56,i/29),
                                                   ((j+1)/56,(i+1)/29),(j/56,(i+1)/29)])
    for j in range(n):
        g.face('cloth',[(x-.105,2.56,z),rings[0][(j+1)%n],rings[0][j]])
    for i in (-1,-2):
        g.tube('leather' if i==-1 else 'cloth',rings[i]+[rings[i][0]],.009,5)
    for j in (13,42,71,99):
        g.tube('cloth',[ring[j] for ring in rings[4:]],.014,6)

    # A few stacked transport cases at the near end of the facility.
    for i,(cx,cz) in enumerate(((-5.23,9.86),(5.36,10.63),(-4.62,11.72)),1):
        for layer in range(2):
            g.object(f'case-{i}-{layer}', f'Transport case {i} / {layer+1}')
            h = .30+.64*layer
            w = 1.44-.29*layer
            g.box('olive' if not layer else 'navy',(cx,h,cz),(w,.62,1.14),bevel=.034)
            g.box('brass',(cx,h+.17,cz),(w+.012,.031,1.163))
            for u in (-1,1):
                g.box('steel',(cx+u*w*.34,h,cz),(.043,.633,1.176))
                g.box('iron',(cx+u*w*.499,h,cz),(.022,.606,1.174))
                g.box('brass',(cx+u*w*.25,h+.118,cz+.585),(.113,.124,.042),bevel=.008)
        g.object(f'coil-{i}', f'Rubber coil {i}')
        for j in range(5):
            g.torus('rubber',(cx+.029*sin(j),1.29+j*.053,cz),(0,1,0),.459-.023*j,.031,32,8)


def build(dest):
    g = Mesh()
    ground(g)
    walls(g)
    roof(g)
    crane(g)
    utilities(g)
    dust_cover(g)
    for name,module in (('13 | Stores, test bench and extraction fan',workshop),
                        ('14 | Engine service trolley',turbine),('15 | Athletics stores',equipment)):
        g.section = name
        module.build(g)
    occlusion(g)
    return g.save(dest,library())


if __name__=='__main__':
    build(PACKAGE/'Assets/Models/Depot02.glb')
