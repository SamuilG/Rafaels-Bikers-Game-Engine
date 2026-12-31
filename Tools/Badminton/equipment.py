"""Stored gym equipment along the right sideline. Metres, Y up, court to -X."""
from math import cos, pi, sin, tau
from random import Random


FLOOR = -.018


def _castor(g, x, z):
    # The rubber touches the floor. Fork tabs sit outside the wheel hub.
    y = FLOOR + .056
    g.cyl("rubber", (x, y, z-.019), (x, y, z+.019), .056, 12)
    g.cyl("steel", (x, y, z-.021), (x, y, z+.021), .034, 10)
    for side in (-1, 1):
        g.box("iron", (x, y+.037, z+side*.026), (.033, .095, .008))
    g.cyl("brass", (x, y, z-.033), (x, y, z+.033), .011, 6)
    g.box("steel", (x, y+.088, z), (.062, .014, .065))


def _table(g, z, paint):
    x = 7.36
    # Two full-size halves, folded inwards along the shared net edge.
    for side in (-1, 1):
        angle = side*.119
        c, s = cos(angle), sin(angle)

        def panel(mat, dx, dy, dz, size, bevel=0):
            pos = (x + side*.122 + dx*c - dy*s, 1.107 + dy*c + dx*s, z + dz)
            g.box(mat, pos, size, rot=(0, 0, angle), bevel=bevel)

        panel("iron", 0, 0, 0, (.055, 1.381, 1.535), .006)
        panel(paint, side*.03, 0, 0, (.013, 1.37, 1.525))
        face = side*.037
        for end in (-1, 1):
            panel("cream", face, end*.673, 0, (.002, .020, 1.522))
            panel("cream", face, 0, end*.752, (.002, 1.325, .019))
            panel("steel", 0, end*.646, .769, (.058, .077, .007))
            panel("steel", 0, end*.646, -.769, (.058, .077, .007))
        panel("cream", face, 0, 0, (.002, .008, 1.484))
        # The folded legs follow the back of each leaf.
        for end in (-1, 1):
            panel("iron", -side*.044, .13, end*.57, (.025, .82, .026))
        panel("steel", -side*.044, .54, 0, (.025, .027, 1.165))

    g.box("iron", (x, .205, z), (.07, .05, 1.40))
    for end in (-1, 1):
        zz = z + end*.685
        g.box("iron", (x, .158, zz), (.86, .05, .055))
        for side in (-1, 1):
            foot = x + side*.378
            _castor(g, foot, zz)
            g.beam("iron", (foot, .176, zz), (x+side*.17, .73, zz), .033)
            g.cyl("chrome", (x+side*.165, .69, zz), (x-side*.12, .19, zz), .009, 7)
            g.cyl("steel", (x+side*.17, .73, zz), (x+side*.17, .73, zz+end*.10), .023, 8)
        g.box("iron", (x, .73, zz), (.35, .042, .038))
        g.box("red", (x, .727, zz+end*.023), (.073, .026, .01))


def _hurdles(g):
    for row, paint in enumerate(("red", "teal", "ochre", "red")):
        g.object(f'hurdle-{row+1}', f'Hurdle {row+1}')
        x, z, h = 6.79 + row*.29, .504 + row*.059, .619 + row*.085
        g.box("cream", (x, h, z), (.034, .072, 1.165), bevel=.004)
        for side in (-1, 1):
            zz = z + side*.537
            g.box(paint, (x, h, z+side*.368), (.035, .073, .182))
            g.box("iron", (x, h-.04, zz), (.045, .036, .054))
            g.cyl(paint, (x, h-.042, zz), (x, .248, zz), .017, 8)
            g.cyl("cream", (x, .279, zz), (x, .013, zz), .021, 8)
            g.cyl("steel", (x, .277, zz), (x, .251, zz), .024, 8)
            g.cyl("chrome", (x-.026, .22, zz), (x+.026, .22, zz), .006, 5)
            g.box(paint, (x-.265, .006, zz), (.612, .042, .033))
            for dx in (-.563, .03):
                g.box("rubber", (x+dx, .006, zz), (.05, .048, .041))


def _bench(g):
    x, z = 7.194, 2.84
    rng = Random(314)
    for end in (-1, 1):
        zz = z+end*.966
        for side in (-1, 1):
            foot = x + side*.173
            g.box("rubber", (foot, FLOOR+.014, zz), (.074, .028, .079))
            g.beam("oak", (foot, FLOOR+.022, zz), (x+side*.13, .385, zz), .061, .07)
            g.beam("wood", (x+side*.15, .19, zz), (x+side*.15, .365, zz-end*.215), .035)
        g.box("oak", (x, .363, zz), (.443, .071, .088), bevel=.004)
        g.box("wood", (x, .142, zz), (.312, .062, .06))
    g.box("oak", (x, .147, z), (.063, .081, 1.935))
    for side in (-1, 1):
        g.box("oak", (x+side*.145, .35, z), (.035, .095, 1.847))
    for plank in (-1, 0, 1):
        xx = x+plank*.15
        g.box("wood", (xx, .422, z), (.143, .048, 2.633), bevel=.006)
        for end in (-1, 1):
            for offset in (-.039, .039):
                g.cyl("rust", (xx+offset, .445, z+end*.966), (xx+offset, .448, z+end*.966), .006, 6)
        for _ in range(16):
            dx, dz = rng.uniform(-.062, .062), rng.uniform(-1.1, 1.1)
            g.box(rng.choice(("oak", "rust", "oak")), (xx+dx, .4464, z+dz),
                  (rng.uniform(.001, .0035), .001, rng.uniform(.058, .365)))


def _ropes(g):
    # A two-post rack stands flush along the wall side of the bench.
    x, z = 7.969, 2.39
    for side in (-1, 1):
        zz = z + side*1.143
        g.box("iron", (x, 1.038, zz), (.041, 2.112, .041))
        g.box("iron", (x-.155, FLOOR+.013, zz), (.413, .026, .087))
        g.beam("steel", (x-.284, .008, zz), (x, .326, zz), .025)
    g.box("oak", (x, 2.011, z), (.076, .152, 2.438), bevel=.008)
    for number, paint in enumerate(("olive", "red", "teal", "red", "olive", "red")):
        zz = z + (number-2.5)*.381
        g.cyl("iron", (x-.04, 2.02, zz), (x-.205, 2.02, zz), .016, 8)
        g.ball("brass", (x-.207, 2.02, zz), .024, 8)
        # A double fold over a peg, two loose ends and turned wooden grips.
        cord = ("cloth", "red", "cream", "rubber", "olive", "red")[number]
        low = .81 + .049*(number % 3)
        for loop in range(2):
            xx = x - .105 - loop*.032
            path = [(xx, 1.989 + .058*sin(i*pi/8), zz+.058*cos(i*pi/8)) for i in range(9)]
            path.extend([(xx-.02, 1.69, zz-.1), (xx-.02, 1.36, zz-.093)])
            if loop:
                # The returned rope forms a rounded hanging bight.
                path.extend([(xx-.028, low+.19-.098*sin(i*pi/8), zz-.081*cos(i*pi/8)) for i in range(9)])
                path.extend([(xx-.02, 1.36, zz+.093), (xx-.02, 1.69, zz+.1), path[0]])
            else:
                path = [(xx-.028, low+.26, zz+.049), (xx-.02, 1.36, zz+.093),
                        (xx-.02, 1.69, zz+.1)] + path + [(xx-.028, low+.26, zz-.049)]
            g.tube(cord, path, .009, 6)
        for side in (-1, 1):
            cx, cz = x-.133, zz+side*.049
            g.cyl("brass", (cx, low+.265, cz), (cx, low+.22, cz), .014, 7)
            g.cyl(paint, (cx, low+.226, cz), (cx, low+.058, cz), .021, 8, .029)
            g.cyl("wood", (cx, low+.058, cz), (cx, low+.032, cz), .03, 8)
            g.cyl("cream", (cx, low+.199, cz), (cx, low+.185, cz), .024, 8)


def _ball(g, pos, mat, angle):
    g.ball(mat, pos, .116, 16)
    c, s = cos(angle), sin(angle)
    if mat == "cream":
        # Volleyball panel bands, oblique to the seams on the balls beside it.
        g.torus("navy", pos, (c, s, 0), .115, .009, 20, 5)
        g.torus("ochre", pos, (-s, c, 0), .115, .009, 20, 5)
        g.torus("leather", pos, (0, 0, 1), .115, .0023, 20, 5)
        return
    g.torus("rubber", pos, (c, s, 0), .115, .0027, 20, 5)
    g.torus("rubber", pos, (-s, c, 0), .115, .0027, 20, 5)
    for side in (-1, 1):
        seam = []
        for i in range(25):
            t = tau * i/24
            a = side*(.572+.232*cos(2*t))
            u, v = .115*cos(a)*cos(t), .115*cos(a)*sin(t)
            seam.append((pos[0]+c*u-s*v, pos[1]+s*u+c*v, pos[2]+.115*sin(a)))
        g.tube("rubber", seam, .0027, 5)


def _cart(g):
    x, z = 5.731, -2.74
    for side in (-1, 1):
        xx, zz = x+side*.271, z+side*.39
        for end in (-1, 1):
            pz = z+end*.39
            _castor(g, xx, pz)
            g.box("steel", (xx, .475, pz), (.023, .686, .023))
        for y in (.149, .798):
            g.box("steel", (xx, y, z), (.024, .032, .798))
            g.box("steel", (x, y, zz), (.53, .032, .024))
        for i in range(1, 11):
            y = .149+i*.059
            g.box("steel", (xx, y, z), (.005, .005, .78))
            g.box("steel", (x, y, zz), (.542, .005, .005))
        for i in range(-6, 7):
            g.box("steel", (xx, .474, z+i*.056), (.005, .647, .005))
        for i in range(-4, 5):
            g.box("steel", (x+i*.06, .474, zz), (.005, .647, .005))
        g.tube("iron", [(xx, .78, z+.39), (xx, .941, z+.471), (xx, .941, z+.54)], .012, 7)
    g.box("iron", (x, .15, z), (.533, .022, .76))
    g.cyl("rubber", (x-.284, .941, z+.54), (x+.284, .941, z+.54), .018, 10)
    colors = ("leather", "cream", "orange", "rust", "orange", "leather",
              "orange", "rust", "cream", "cream", "leather", "orange",
              "leather", "orange", "cream", "orange", "cream", "rust")
    for i, mat in enumerate(colors):
        layer, index = divmod(i, 6)
        pos = (x + (.12 if index % 2 else -.12) + .009*sin(layer*3),
               .277+layer*.233, z+(index//2 - 1)*.238 + .009*cos(layer*3))
        _ball(g, pos, mat, i*1.62 + .32)


def _vault(g):
    x, z = 6.054, -10.757
    # Five nested, tapering wooden sections with recessed hand slots.
    for i in range(5):
        y = FLOOR + .122 + i*.245
        w, length = .937-i*.081, 1.396-i*.057
        g.box("oak", (x, y-.111, z), (w+.009, .022, length+.009), bevel=.004)
        g.box("wood", (x, y+.011, z), (w, .223, length), bevel=.008)
        for sign in (-1, 1):
            zz = z+sign*length*.5
            g.box("oak", (x, y, zz), (.262, .093, .015), bevel=.007)
            g.box("black", (x, y, zz+sign*.006), (.233, .065, .016), bevel=.006)
            for end in (-1, 1):
                xx = x+end*(w*.5-.035)
                g.box("leather", (xx, y-.011, zz), (.04, .178, .009))
                for dy in (-.076, .058):
                    g.cyl("brass", (xx,y+dy,zz), (xx,y+dy,zz+sign*.011), .008, 6)
    for dy, mat, w, h in ((1.24, "oak", .594, .056), (1.338, "leather", .633, .184)):
        g.box(mat, (x, FLOOR+dy, z), (w, h, 1.208), bevel=h*.32)
    for sign in (-1, 1):
        g.cyl("oak", (x+sign*.318, 1.3, z-.547), (x+sign*.318, 1.3, z+.547), .006, 6)


def _lockers(g):
    x, z = 7.581, -11.582
    g.box("iron", (x, .051, z), (.514, .138, 3.539))
    g.box("iron", (x, 1.066, z), (.553, 1.9, 3.611), bevel=.009)
    g.box("steel", (x, 2.032, z), (.589, .047, 3.647), bevel=.005)
    for i, paint in enumerate(("olive", "olive", "steel", "olive", "olive", "teal", "olive", "olive")):
        zz = z+(i-3.5)*.449
        g.box(paint, (x-.287, 1.07, zz), (.038, 1.864, .435), bevel=.007)
        g.box("iron", (x-.309, 1.64, zz), (.011, .083, .153))
        g.box("cream", (x-.315, 1.64, zz), (.004, .055, .123))
        for y in (.294, 1.787):
            for v in range(4):
                g.box("iron", (x-.307, y+.037*v, zz), (.008, .017, .261))
                g.box(paint, (x-.31, y+.037*v+.01, zz), (.015, .017, .272))
        for y in (.306, 1.715):
            g.cyl("rust", (x-.308, y, zz-.216), (x-.308, y+.093, zz-.216), .011, 6)
        g.box("iron", (x-.312, 1.046, zz+.144), (.019, .201, .054))
        g.tube("steel", [(x-.312, 1.123, zz+.144), (x-.359, 1.123, zz+.144),
                         (x-.359, 1.034, zz+.144), (x-.312, 1.034, zz+.144)], .009, 6)
        g.cyl("brass", (x-.319, .982, zz+.144), (x-.33, .982, zz+.144), .014, 8)


def build(g):
    g.object('table-navy', 'Folded table (navy)')
    _table(g, -2.613, "navy")
    g.object('table-teal', 'Folded table (teal)')
    _table(g, -.966, "teal")
    _hurdles(g)
    g.object('gym-bench', 'Gym bench')
    _bench(g)
    g.object('rope-rack', 'Skipping rope rack')
    _ropes(g)
    g.object('ball-cart', 'Ball cart')
    _cart(g)
    g.object('vault', 'Vaulting box')
    _vault(g)
    g.object('lockers', 'Locker bank')
    _lockers(g)
