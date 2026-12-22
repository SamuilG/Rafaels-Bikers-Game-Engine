"""Rebuild both self-contained skinned players with Blender 4.5.

blender -b -t 2 --factory-startup --python-exit-code 1 -P Tools/Badminton/players.py

All transforms use glTF axes in metres (+Y up, -Z forward). Geometry is
authored relative to its driving joint. Bake the ready pose as the bind
pose as well, so a static mesh preview has the same silhouette.
"""
from collections import defaultdict
import json
from math import sin, cos, radians, tau, pi, sqrt, exp, atan2
from pathlib import Path
import struct
import sys

import numpy as np
from mathutils import Vector as V, Matrix as M, Quaternion

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gear

DEST = Path(__file__).resolve().parents[2] / 'Projects/Badminton/Badminton.steer/Assets/Models'
SIDES = [('Left', -1), ('Right', 1)]


def transform(at, x=0, y=0, z=0):
    m = M.Translation(V(at))
    for axis, degrees in (('Y', y), ('X', x), ('Z', z)):
        m @= M.Rotation(radians(degrees), 4, axis)
    return m


def frame(at, up, back):
    y = V(up).normalized()
    x = y.cross(V(back)).normalized()
    z = x.cross(y)
    assert x.length > .99
    m = M((x, y, z)).transposed().to_4x4()
    m.translation = at
    return m


def bend(start, end, pole, a, b, *, soft=False):
    """Analytic two-link IK, with -Y pointing down each limb."""
    axis = end - start
    # Start easing arm extension before the two-link singularity. A hard
    # clamp here makes the elbow pop as the wrist comes back into reach.
    reach = axis.length
    if soft and reach > a+b-.025:
        reach = a+b-.005-.020*exp(-(reach-(a+b-.025))/.020)
    reach = min(reach, a+b-.00005)
    axis.normalize()
    d = (reach*reach+a*a-b*b)/(2*reach)
    toward = (pole - axis*axis.dot(pole)).normalized()
    joint = start + d*axis + toward*sqrt(a*a-d*d)
    end = start + reach*axis
    return frame(start, start-joint, -toward), frame(joint, joint-end, -toward), end


# Each pose describes pelvis offset and yaw, chest tilt/yaw/bank, gaze,
# wrist positions, direction of racket shaft and face normal toward player.
READY = [.0, .881, .067, -7, -15, -9, 1, -4,
         .316, 1.112, -.40, -.313, 1.122, -.421, .24, .94, -.39, .15, .1, .98]
UP = [-.021, .904, .058, -5, -13, -8, 0, -2,
      .288, 1.151, -.398, -.31, 1.158, -.432, .19, .93, -.43, .2, .16, .97]
DOWN = [.024, .849, .086, -9, -17, -12, 2, -6,
        .338, 1.067, -.41, -.338, 1.079, -.412, .29, .96, -.36, .1, .2, .97]
# Right-handed receiving stances. The low guard presents the racket in
# front of the lead knee. In the high guard the left shoulder faces the net.
LOW_GUARD = [.024,.774,.046,16, -32,11,-2,1, .247,.909,-.565, -.218,1.023,-.509,
             .39,.39,-.84, .62,.53,.67]
HIGH_GUARD = [.039,.911,.045,-42, -8,-57,3,-9, .522,1.385,.036, -.126,1.309,-.574,
              .18,.96,.20, -.19,-.18,.95]
SWITCH_FRAMES = 20

# A guard keeps the stance's pelvis and planted feet. The first four
# numbers below are chest pitch, yaw, roll and head yaw. Then come the
# two wrists, shaft and face normal. Elbow poles are in model space.
GUARDS = {
    'GuardLowUp': LOW_GUARD[:4] + [
        -23,5,-3,0, .245,1.321,-.515, -.333,1.091,-.436,
        -.133,.973,-.023, .48,.06,.82],
    'GuardLowLeft': LOW_GUARD[:4] + [
        -26,30,-3,7, .007,1.108,-.585, -.414,1.033,-.333,
        -.969,.232,-.038, .04,-.226,.962],
    'GuardLowRight': LOW_GUARD[:4] + [
        -25,-10,2,-6, .417,1.063,-.508, -.361,1.103,-.433,
        .533,.668,-.518, .042,-.088,.96],
    # Overhead guard stays in front; raise the free hand to sight the
    # shuttle and draw the racket behind the shoulder only in the stroke.
    'GuardHighUp': HIGH_GUARD[:4] + [
        -9,-44,3,-8, .484,1.418,-.127, -.194,1.376,-.552,
        -.167,.983,.078, -.091,-.08,.981],
    'GuardHighLeft': HIGH_GUARD[:4] + [
        -14,-9,-2,5, .046,1.227,-.462, -.389,1.133,-.305,
        -.807,.514,-.025, .025,.185,.962],
    'GuardHighRight': HIGH_GUARD[:4] + [
        -14,-35,1,-7, .473,1.182,-.302, -.257,1.244,-.502,
        .712,.592,-.364, .15,-.092,.953]
}
ELBOW = {
    'GuardLowUp': (.71,-.55,.48),
    'GuardLowLeft': (.68,-.52,1.01),
    'GuardLowRight': (.84,-.85,.81),
    'GuardHighUp': (.71,-.55,.96),
    'GuardHighLeft': (.86,-.57,.39),
    'GuardHighRight': (.84,-.85,.86),
}


def breathing(pose, guard=None):
    if guard:
        # Keep the feet planted. Load the stance first, then let the two
        # hands react on different beats. A pulse through the knees lifts
        # the tip last. The two half cycles have different depths.
        side = -1 if guard.endswith('Left') else 1
        high = guard.startswith('GuardHigh')
        keys = [(0,pose)]
        for f in range(12,96,12):
            t = tau*f/96
            sway, sink, spring = sin(t), .5*(1-cos(t)), sin(2*t)
            p = pose.copy()
            p[0] += side*(.021*sway-.006*spring)
            p[1] += .011*spring-(.021 if high else .028)*sink
            p[2] -= .021*sink+.007*sway
            p[3] -= side*2.9*sway
            p[4] += 1.1*sway-1.6*sink
            p[5] += side*(1.3*spring-1.8*sway)
            p[6] -= 1.4*side*sway
            p[7] += side*(.7*spring-1.1*sink)
            p[8] += side*(.019*sway+.012*sink)
            p[9] += .027*sway-.012*spring+.022*sink
            p[10] -= .034*sink-.014*spring
            p[11] -= side*(.020*sway+.019*sink)
            p[12] += .017*spring-.019*sway-.010*sink
            p[13] += .024*sink-.011*sway
            p[14] -= side*(.042*sink-.019*spring)
            p[15] += .046*sway+.032*sink
            p[16] += .032*spring-.032*side*sway
            keys.append((f,p))
        return [*keys,(96,pose)]
    # Shift pressure slightly between the feet without moving either sole.
    def shift(s):
        p = pose.copy()
        for i, d in ((0,-.008),(1,.012),(4,1.3),(5,1),(8,-.009),(9,.018),
                     (10,-.006),(12,.016),(15,.022),(16,-.014)):
            p[i] += d*s
        return p
    return [(0,pose), (24,shift(1)), (48,pose), (72,shift(-1)), (96,pose)]


# Contact frame and extra tangent weights along and across the court.
FPS = 60
STROKES = {'Forehand': (30, 1.09, .80), 'Drive': (12, 1.22, .93),
           'Low': (11, 2.0, .89), 'Backhand': (11, 3.4, .99),
           'Overhead': (11, 1.5, .75), 'Serve': (11, 2.5, 1.1)}

# Rotation of the pelvis leads the chest. The wrist accelerates before
# the head of the racket, then folds back towards the left hip.
CONTACT = [.084,.895,-.061,12, -14,12,2,-18, .493,1.418,-.665, -.481,1.147,-.299, .865,.38,-.34, .1,0,1]
CLIPS = {
    'Ready': [(0, READY), (24, UP), (48, READY), (72, DOWN), (96, READY)],
    'Forehand': [
        (0, READY),
        (7, [.019,.898,.071,-13, -13,-15,1,-9, .395,1.175,-.347, -.290,1.191,-.468, .21,.955,-.22, .28,.04,.95]),
        (15,[.118,.803,.126,-33, -19,-42,-4,-21, .617,1.293,.070, -.066,1.329,-.513, .253,.93,.277, .11,-.06,1]),
        (20,[.142,.781,.114,-29, -17,-54,-7,-28, .695,1.313,.239, .011,1.379,-.539, .331,.78,.521, -.21,-.18,.94]),
        (24,[.142,.814,.068,-14, -16,-43,-6,-28, .746,1.330,.065, -.108,1.340,-.543, .646,.507,.581, -.375,-.22,.923]),
        (27,[.120,.868,-.004,1, -15,-18,-2,-24, .721,1.372,-.307, -.297,1.235,-.490, .862,.406,.302, -.304,-.08,.96]),
        (30, CONTACT),
        (33,[.021,.902,-.113,20, -12,34,5,-7, .187,1.383,-.805, -.571,1.112,-.159, .282,.635,-.751, .478,-.03,.82]),
        (37,[-.061,.864,-.152,26, -11,49,7,4, -.156,1.297,-.762, -.591,1.128,-.023, -.394,.870,-.278, .632,-.17,.835]),
        (43,[-.110,.813,-.142,25, -16,46,6,7, -.329,1.151,-.651, -.551,1.128,-.042, -.73,.592,.277, .67,-.17,.74]),
        (49,[-.100,.818,-.096,17, -18,30,4,6, -.269,1.005,-.581, -.487,1.074,-.151, -.681,.693,.236, .54,.08,.85]),
        (56,[-.025,.882,-.026,4, -14,6,1,3, .042,1.017,-.528, -.431,1.065,-.268, -.198,.938,-.301, .49,.10,.87]),
        (64,[.017,.859,.063,-9, -16,-12,1,-5, .308,1.082,-.409, -.321,1.098,-.394, .283,.918,-.409, .22,.08,.97]),
        (72,READY)],
    # Compact drive for late input. A smaller backswing and a short block
    # out front keep the grip above the waist, both feet planted.
    'Drive': [
        (0, READY),
        (5, [.044,.843,.082,-17, -17,-23,-3,-13, .483,1.168,-.225, -.227,1.195,-.466, .429,.897,.069, .10,-.13,.97]),
        (8, [.063,.846,.058,-12, -17,-27,-3,-17, .562,1.204,-.234, -.210,1.220,-.494, .695,.674,.163, -.17,-.04,.97]),
        (12,[.045,.873,-.031,5, -15,9,1,-15, .397,1.245,-.647, -.420,1.125,-.356, .769,.456,-.447, .145,.07,.98]),
        (15,[.002,.884,-.060,11, -13,25,3,-7, .149,1.208,-.749, -.515,1.048,-.210, .135,.746,-.649, .51,.09,.85]),
        (19,[-.039,.848,-.033,7, -16,20,2,-1, .033,1.133,-.624, -.484,1.025,-.217, -.35,.89,-.229, .572,.085,.84]),
        (24,[-.018,.863,.045,-4, -17,-3,1,-3, .218,1.069,-.463, -.351,1.095,-.378, .016,.945,-.355, .284,.132,.91]),
        (28,READY)],
    # Short, crouching forehand. The racket drops below the grip and
    # brushes upwards while the free arm balances the sideways lean.
    'Low': [
        (0, READY),
        (4, [.040,.823,.068,-13, -21,-17,-6,-12, .472,1.004,-.263, -.263,1.133,-.416, .921,.381,-.080, .09,-.01,.99]),
        (8, [.103,.741,.027,-13, -25,-22,-13,-19, .573,.828,-.225, -.325,1.014,-.357, .793,-.557,.178, -.16,-.08,.98]),
        (11,[.116,.735,-.045,1, -28,3,-11,-17, .450,.798,-.595, -.440,.988,-.263, .737,-.416,-.466, .21,-.28,.966]),
        (15,[.07,.779,-.094,11, -22,19,-6,-9, .181,.924,-.783, -.496,1.016,-.168, .379,.34,-.845, .54,.25,.82]),
        (20,[.015,.839,-.066,8, -17,13,0,-3, .031,1.131,-.634, -.475,1.077,-.209, -.185,.835,-.512, .55,.02,.89]),
        (25,[-.011,.866,.012,-1, -16,0,2,-1, .209,1.144,-.529, -.395,1.099,-.324, .035,.953,-.387, .27,.1,.94]),
        (30,READY)],
    # Reach across the body, then extend the elbow towards the shuttle.
    'Backhand': [
        (0, READY),
        (5, [-.053,.844,.027,13, -16,24,4,11, .058,1.137,-.565, -.425,1.135,-.260, -.59,.77,-.234, .37,.02,.94]),
        (8, [-.093,.829,.008,18, -16,42,6,21, -.166,1.119,-.555, -.506,1.17,.004, -.835,.456,.304, .31,.07,.93]),
        (11,[-.083,.852,-.057,11, -17,31,4,18, -.26,1.164,-.75, -.53,1.139,-.106, -.88,.326,-.335, .32,-.03,.95]),
        (15,[-.026,.867,-.067,0, -15,12,0,7, .026,1.221,-.751, -.47,1.119,-.31, -.209,.856,-.45, .18,.12,.99]),
        (20,[.016,.846,-.013,-7, -16,-7,-3,0, .415,1.30,-.514, -.309,1.096,-.422, .463,.839,-.211, -.085,.16,.965]),
        (25,[.01,.855,.047,-10, -17,-14,-2,-4, .393,1.15,-.383, -.296,1.1,-.436, .416,.889,-.242, .013,.1,.988]),
        (30,READY)],
    'Overhead': [],  # Populated with the overhead stroke library below.
    # A short service push with the string bed below the hand. Release
    # the shuttle with the left hand before the racket comes through.
    'Serve': [
        (0, READY),
        (5, [.024,.858,.032,-11, -16,-14,-1,-6, .397,1.112,-.282, -.059,1.197,-.652, .945,.172,-.267, .069,-.10,.99]),
        (8, [.026,.856,.022,-8, -18,-13,-2,-8, .36,1.028,-.287, -.094,1.206,-.632, .84,-.489,.061, -.05,-.19,.98]),
        (11,[.008,.869,-.015,2, -16,6,-1,-5, .167,1.093,-.573, -.31,1.14,-.416, .672,-.346,-.632, .247,-.28,.93]),
        (15,[-.012,.889,-.034,7, -14,14,1,-2, .117,1.254,-.694, -.45,1.092,-.29, .217,.521,-.829, .489,-.017,.851]),
        (20,[-.021,.887,-.013,4, -13,8,2,-1, .153,1.263,-.564, -.411,1.098,-.323, .152,.878,-.393, .36,.12,.912]),
        (25,[-.008,.873,.043,-3, -15,-2,1,-2, .248,1.147,-.452, -.337,1.115,-.391, .2,.927,-.36, .211,.11,.947]),
        (30,READY)],
    'Move': [
        (0,READY),
        (4, [.042,.836,.035,3, -20,-15,-2,-3, .377,1.081,-.309, -.308,1.119,-.517, .351,.91,-.337, .06,.1,.99]),
        (8, [.054,.889,.012,7, -18,-22,-3,-3, .408,1.161,-.265, -.266,1.183,-.569, .408,.854,-.364, -.021,.08,.994]),
        (12,[.042,.861,.047,-1, -18,-13,-2,-5, .338,1.127,-.355, -.302,1.132,-.492, .319,.891,-.348, .098,.11,.985]),
        (16,DOWN),
        (20,[-.042,.832,.041,-15, -21,6,3,2, .242,1.087,-.523, -.383,1.027,-.308, .141,.91,-.403, .247,.084,.969]),
        (24,[-.054,.89,.006,-21, -18,12,3,3, .181,1.208,-.563, -.414,1.129,-.278, .083,.892,-.421, .33,.039,.944]),
        (28,[-.042,.858,.037,-13, -18,4,2,2, .245,1.144,-.481, -.359,1.098,-.353, .173,.912,-.359, .227,.04,.96]),
        (32,READY)],
    'ReadyLow': breathing(LOW_GUARD),
    'ReadyHigh': breathing(HIGH_GUARD),
    # Lead with the hips, turn the shoulders and draw up the racket last.
    # The match can sample this single transfer in either direction.
    'SwitchStance': [
        (0,LOW_GUARD),
        (4,[-.028,.767,.080,8, -31,8,-1,0, .260,.927,-.516, -.233,1.038,-.492, .39,.45,-.81, .57,.52,.71]),
        (10,[-.009,.853,.164,-17, -21,-14,1,-4, .358,1.105,-.289, -.242,1.147,-.410, .37,.84,-.46, .19,.29,.96]),
        (15,[.057,.897,.102,-38, -12,-44,3,-8, .507,1.281,-.038, -.159,1.267,-.538, .29,.95,-.08, .059,.07,.98]),
        (SWITCH_FRAMES,HIGH_GUARD)],
    **{name:breathing(pose,name) for name,pose in GUARDS.items()}
}


def stance_shoe(side, f):
    # Right foot steps back, then left foot steps forward. Use disjoint
    # swing intervals so a sole always supports the body, even in reverse.
    if side == 'Right':
        a, b, start = (.257,-.268,-7), (.236,.275,-55), 0
    else:
        a, b, start = (-.271,.215,32), (-.236,-.225,-6), 10
    u = min(1, max(0, (f-start)/10))
    t = u*u*(3-2*u)
    x, z, yaw = (lo+(hi-lo)*t for lo,hi in zip(a,b))
    lift = sin(pi*u)**2
    return transform((x, .088+.078*lift, z), x=-9*lift, y=yaw)


def footwork(f):
    """Step on the left, pivot about the right toe, then recover."""
    def ramp(start, end):
        x = max(0, min(1, (f-start)/(end-start)))
        return x*x*(3-2*x)
    front = ramp(8,21) - ramp(52,65)
    lift = .047 * sin(pi*front)
    pivot = ramp(23,39) - ramp(40,50)
    roll = ramp(19,34) - ramp(40,54)
    return (front, lift, pivot, roll)


def shoe(side, steps, move_frame=None):
    front, lift, pivot, roll = steps
    if move_frame is not None:
        # A skimming recovery step. The planted foot stays still while
        # the other foot tucks in, passes the ankle and reaches out.
        phase = ((move_frame + (16 if side == 'Right' else 0)) % 32) / 16
        swing = sin(pi*phase)**2 if phase < 1 else 0.
        s = -1 if side == 'Left' else 1
        return transform((s*(.322-.149*swing), .088+.125*swing,
                          s*.132+.145*swing*cos(pi*phase)),
                         x=-14*swing, y=-s*(19-13*swing))
    if side == 'Left':
        return transform((-.322-.016*front, .088+lift, -.132-.093*front), y=19-14*front)
    # Frontmost point of the outsole's flat contact patch, in foot space.
    toe = V((0,-.088,-.191))
    anchor = transform((.322,.088,.132), y=-19) @ toe
    return transform(anchor, x=-17*roll, y=-19+23*pivot) @ M.Translation(-toe)


def pose_at(clip, f):
    keys = CLIPS[clip]
    # Hermite interpolation with time-aware tangents. Hold the first
    # and last key gently so each action also works as an isolated clip.
    for i in range(1, len(keys)):
        if f <= keys[i][0]:
            ta, a = keys[max(0, i-2)]
            tb, b = keys[i-1]
            tc, c = keys[i]
            td, d = keys[min(len(keys)-1, i+1)]
            u = (f-tb)/(tc-tb)
            h = u*u*(3-2*u)
            l = u*(1-u)**2*(tc-tb)/(tc-ta) if ta != tb else 0
            r = u*u*(u-1)*(tc-tb)/(td-tb) if tc != td else 0
            pose = [b0+h*(c0-b0)+l*(c0-a0)+r*(d0-b0) for a0,b0,c0,d0 in zip(a,b,c,d)]
            # Shape the tangent on both sides of impact. Emphasize the
            # forward component of the shaft while preserving the pose.
            hit, forward, lateral = STROKES.get(clip, (None, 0, 0))
            if hit in (tb,tc):
                tangent = l if tb == hit else r
                for j in range(14,20):
                    delta = c[j]-a[j] if tb == hit else d[j]-b[j]
                    boost = forward if j == 16 else lateral
                    pose[j] += boost*tangent*delta
            if clip == 'Forehand':
                pose.extend(footwork(f))
            elif clip == 'Move':
                pose.extend((0,0,0,0,0,f))
            return pose


def leg(hips, sole, s, planted):
    hip = hips @ V((s*.098,0,0))
    ankle = sole.translation
    knee = sole.to_3x3() @ V((0,0,-1)) if planted else V((s*.42,0,-1))
    thigh, shin, foot = bend(hip, ankle, knee, .45,.458)
    assert (foot-ankle).length < .0001, 'Foot left the floor'
    return thigh, shin


def limit_grip(hand, elbow):
    """Limit wrist bend while keeping the grip rigid on the shaft."""
    wrist = hand.translation
    along = (wrist-elbow).normalized()
    palm = -hand.to_3x3().col[2]
    angle = palm.angle(along)
    if angle > radians(54):
        limit = radians(54)+radians(4)*(1-exp(-(angle-radians(54))/radians(4)))
        adjust = Quaternion(palm.cross(along), angle-limit)
        hand = adjust.to_matrix().to_4x4() @ hand
        hand.translation = wrist
    return hand


def rig(p, small, stance=None, guard=None, *, stroke=False):
    bones = {}
    parents = {}

    def add(name, parent, matrix):
        bones[name] = matrix
        parents[name] = parent
        return matrix

    add('Root', None, M.Identity(4))
    hips = add('Hips', 'Root', transform(p[:3], y=p[3]))
    spine = add('Spine', 'Hips', transform(hips @ V((0,.096,0)), p[4]*.64, (p[3]+p[5])*.5, p[6]*.5))
    chest = add('Chest', 'Spine', transform(spine @ V((0,.159,0)), *p[4:7]))
    neck = add('Neck', 'Chest', transform(chest @ V((0,.274,0)), -6, p[7]))
    add('Head', 'Neck', transform(neck @ V((0,.068,-.012)), 4, p[7]))
    steps = p[20:24] or (0,0,0,0)
    rise = p[24] if len(p) > 24 else 0
    move_frame = p[25] if len(p) > 25 else None
    wind = steps[2]
    for side,s in SIDES:
        sole = stance_shoe(side,stance) if stance is not None else shoe(side,steps,move_frame)
        thigh,shin = leg(hips,sole,s,stance is not None)
        add(side+'UpperLeg', 'Hips', thigh)
        add(side+'LowerLeg', side+'UpperLeg', shin)
        add(side+'Foot', side+'LowerLeg', sole)
        add(side+'Toes', side+'Foot', sole @ transform((0,-.053,-.128)))

        wrist = V(p[8:11] if s == 1 else p[11:14])
        pivot = (s*.074,.213,0)
        span = V((s*(.103 if small else .126), 0, 0))
        advance = elevate = 0
        if stroke or guard in GUARDS:
            # Swing the collarbone around its sternum end, preserving
            # its length and the wrist target in space.
            reach = (chest.inverted() @ wrist)-V(pivot)-span
            advance = s*max(-10,min(12,30*(-reach.z-.20)))
            elevate = s*max(-5,min(13,22*reach.y))
        clavicle = add(side+'Shoulder', 'Chest', chest @ transform(pivot,y=advance,z=elevate))
        shoulder = clavicle @ span
        pole = (.61+.46*wind, -1+.63*wind, .36+.41*wind) if s==1 else (-.61,-1,.36+.54*wind)
        if stroke and s==-1:
            # Counter-arm trails the chest. Keep the elbow pole behind it
            # even while the forearm folds across the body.
            pole = (-.62,-.64,1.58)
        if s==1 and guard in ELBOW:
            pole = ELBOW[guard]
        if s == 1 and rise:
            pole = (.61+.09*rise, -1+1.7*rise, .36+.88*rise)
        upper,lower,wrist = bend(shoulder, wrist, V(pole), .319,.278, soft=True)
        add(side+'UpperArm', side+'Shoulder', upper)
        if s == 1:
            hand = frame(wrist, p[14:17], p[17:20])
            if stroke:
                hand = limit_grip(hand,lower.translation)
            # Split pronation between forearm and hand. Rotation about the
            # long axis leaves both elbow and wrist positions unchanged.
            shaft = lower.to_3x3().transposed() @ hand.to_3x3().col[1]
            twist = atan2(shaft.x, shaft.z) + radians(47)
            # Overhead pronation crosses the atan2 cut. Wrap *before*
            # distributing the rotation across the forearm and hand.
            if rise and twist > pi:
                twist -= tau
            if stroke:
                twist = max(-1.45,min(1.45,twist))
            lower = lower @ M.Rotation(.55*twist, 4, 'Y')
        add(side+'LowerArm', side+'UpperArm', lower)
        if s == 1:
            add('RightHand', 'RightLowerArm', hand)
            grip = add('RacketSocket', 'RightHand', hand @ transform((0,0,-.062)))
            forearm = wrist - lower.translation
            assert forearm.angle(grip.translation-wrist) < radians(60), 'Excessive wrist bend'
        else:
            add('LeftHand', 'LeftLowerArm', frame(wrist, (0,1,.16), lower.translation-wrist))
    if small:
        for matrix in bones.values():
            matrix.translation *= .932
    return bones, parents


def local_poses(world, parents):
    for name,m in world.items():
        parent = parents[name]
        local = world[parent].inverted() @ m if parent else m
        q = local.to_quaternion().normalized()
        yield list(local.translation), [q.x,q.y,q.z,q.w]


def layer_guard(base, parents, low, high, weight, yaw=0):
    """Keep the original footwork. Rotate the spine in court space and
    interpolate the arms in joint space so bone lengths stay constant."""
    spine = base['Spine']
    chest = low['Spine'].lerp(high['Spine'], weight)
    chest.translation = spine.translation
    base['Spine'] = chest @ transform((0,0,0), y=yaw)
    upper = {'Spine'}
    for name, parent in parents.items():
        if parent not in upper:
            continue
        a = low[parent].inverted() @ low[name]
        b = high[parent].inverted() @ high[name]
        base[name] = base[parent] @ a.lerp(b, weight)
        upper.add(name)
    return base


def animations_for_player(small, parents):
    guards = {}
    for name,keys in CLIPS.items():
        if name=='Overhead':
            yield name,swing_frames(name,None,keys,small,parents)
            continue
        poses = []
        for f in range(keys[-1][0]+1):
            if name in GUARDS:
                stance = SWITCH_FRAMES if name.startswith('GuardHigh') else 0
            else:
                stance = {'ReadyLow':0, 'ReadyHigh':SWITCH_FRAMES, 'SwitchStance':f}.get(name)
            world,_ = rig(pose_at(name,f),small,stance,name)
            poses.append(world)
        if name in GUARDS:
            guards[name] = poses
        yield name,poses

    # Match the 32-frame movement loop exactly, even on a mid-step flick.
    for name, poses in guards.items():
        steps = []
        for f in range(33):
            pose = pose_at('Move',f)
            world,_ = rig(pose,small)
            # A footwork cycle is one third as long as an idle breath.
            # Attenuate the guard sway when sampling at three times its rate.
            steps.append(layer_guard(world,parents,poses[0],poses[3*f],.36,(pose[3]-READY[3])*.32))
        yield name.replace('Guard','Move'),steps

    # Keep the selected direction all the way through a reversible Tab step.
    for direction in ('Up','Left','Right'):
        low,high = (guards['Guard'+stance+direction][0] for stance in ('Low','High'))
        steps = []
        for f in range(SWITCH_FRAMES+1):
            world,_ = rig(pose_at('SwitchStance',f),small,f)
            u = f/SWITCH_FRAMES
            steps.append(layer_guard(world,parents,low,high,u*u*(3-2*u)))
        yield 'Switch'+direction,steps

    for name,(guard,keys) in SWINGS.items():
        yield name, swing_frames(name,guard,keys,small,parents)



# BWF Shuttle Time, hitting skills (net, lift, drive, clear, smash).
# Author the torso and both arms together. The shot marker is a constraint:
# preserve its original string centre so feed geometry and reach stay stable.
# Frames are sampled at 60 Hz, including the completed return to the guard.
OVERHEAD_SHAFT = [.315,.936,-.17]


def overhead_keys(smash):
    # Counter-arm sighting, pelvis leading, elbow rising ahead of the grip,
    # then forearm rotation. The clear reaches through the shuttle on the
    # way up. The smash breaks down sooner and finishes across the body.
    draw = [.075,.841,.102,-48, 3,-66,7,-14, .546,1.53,.193, -.113,1.79,-.527,
            .05,.884,.46, -.16,-.32,.92, 0,0,.22,.45,.24]
    cock = [.084,.855,.091,-34, 10,-61,13,-19, .519,1.681,.235, -.147,1.767,-.437,
            .04,.55,.87, -.19,-.49,.79, 0,0,.26,.57,.52]
    lead = [.069,.900,.041,-8, 8,-32,15,-15, .518,1.805,.085, -.274,1.565,-.475,
            .18,.54,.86, -.35,-.53,.71, 0,0,.32,.72,.83]
    hit = [.033,.913,-.028,6, -6,4,11,-11, .308,1.815,-.33, -.411,1.249,-.405,
           *OVERHEAD_SHAFT, -.07,.03,.996, 0,0,.32,.79,1.]
    if smash:
        hit[:8] = [.01,.902,.028,-3, -4,-5,7,-12]
        through = [-.022,.834,-.106,24, -26,41,2,0, .102,1.443,-.779, -.551,1.073,-.069,
                   .39,.34,-.87, .5,.50,.45, 0,0,.25,.68,.60]
        sweep = [-.086,.812,-.16,30, -32,62,-7,4, -.239,1.093,-.747, -.569,1.042,.085,
                 -.27,-.54,-.78, .56,.26,.62, 0,0,.16,.41,.24]
        stop = [-.106,.798,-.142,27, -28,58,-6,5, -.361,.961,-.567, -.560,1.003,.087,
                -.63,-.52,-.477, .33,-.31,.86]
        return [(4,draw),(8,cock),(11,lead),(14,hit),(17,through),(21,sweep),(25,stop),
                (32,[-.039,.831,-.068,7, -18,20,2,-1, .033,1.133,-.624, -.484,1.025,-.217,
                     -.35,.89,-.229, .572,.085,.84]), (37,READY)]
    lead[9] -= .075
    lead[15] -= .153
    # Open face, longer reach. Invert the shaft lever about the old centre.
    shaft,back = [.10,.97,.08],[.02,-.12,.98]
    old = frame(hit[8:11],hit[14:17],hit[17:20])
    wrist = old @ V((0,.462,-.062))-frame((0,0,0),shaft,back).to_3x3() @ V((0,.462,-.062))
    hit[8:11],hit[14:17],hit[17:20] = wrist,shaft,back
    return [(5,draw),(8,cock),(11,lead),(14,hit),
            (17,[-.019,.862,-.062,20, -10,31,6,-7, .202,1.82,-.596, -.54,1.139,-.13,
                 .24,.783,-.51, .43,.36,.8, 0,0,.21,.52,.68]),
            (21,[-.068,.852,-.099,22, -18,44,2,3, -.146,1.341,-.782, -.535,1.087,-.078,
                 -.38,.384,-.83, .72,.35,.69, 0,0,.13,.3,.25]),
            (26,[-.069,.819,-.094,17, -20,37,3,6, -.299,1.078,-.598, -.531,1.091,-.053,
                 -.74,.159,-.353, .77,.11,.75]),
            (33,READY)]


def push_keys(kill):
    # Short preparation in front of the chest. A drive stays level after
    # impact. A net kill rolls down immediately and checks in front.
    load = [.05,.832,.065,-15, -9,-32,3,-8, .464,1.382,-.278, -.23,1.290,-.496,
            .37,.901,.15, -.17,-.11,.99]
    punch = [.068,.848,.013,-5, -12,-15,3,-6, .448,1.394,-.462, -.322,1.25,-.468,
             .58,.804,.09, -.20,.02,.92]
    hit = [.045,.865,-.05,5, -14,11,1,-7, .306,1.342,-.692, -.389,1.181,-.336,
           .26,.51,-.34, .23,.34,.91]
    if kill:
        hit[2] += .012
        hit[5] += 1
        hit[11:14] = [-.484,1.102,-.245]
        return [(4,load),(7,punch),(10,hit),
                (13,[.008,.831,-.116,17, -24,31,-4,1, .177,1.233,-.808, -.523,1.069,-.094,
                     .162,-.145,-.96, .62,.51,.68]),
                (16,[-.019,.789,-.113,20, -28,34,-4,0, .074,1.094,-.796, -.552,1.019,-.058,
                     -.16,-.06,-.88, .512,.667,.73]),
                (21,[-.008,.79,-.033,11, -29,18,0,1, .13,1.158,-.661, -.388,.992,-.291,
                     -.292,.58,-.57, .56,.29,.86])]
    return [(4,load),(7,punch),(10,hit),
            (13,[.024,.866,-.079,13, -15,26,3,-3, .126,1.344,-.774, -.486,1.105,-.209,
                 -.216,.62,-.76, .57,.33,.78]),
            (16,[-.001,.843,-.071,14, -18,29,3,0, .03,1.246,-.731, -.482,1.083,-.179,
                 -.471,.655,-.57, .589,.11,.87]),
            (20,[.0,.849,-.009,2, -14,0,2,0, .246,1.264,-.526, -.386,1.104,-.354,
                 -.073,.93,-.385, .38,.23,.92])]


def side_keys(left, action):
    # Racket foot brakes at the cork. On the backhand the elbow comes
    # forward first, with the thumb behind the handle. On the forehand
    # the free arm opens away from the reach to counterbalance the lunge.
    if left:
        prep = [-.052,.799,.046,16, -20,37,4,11, -.089,1.132,-.486, -.477,1.053,-.193,
                -.883,.459,.057, .27,-.108,.942]
        hit = [-.105,.774,-.075,15, -24,32,7,9, -.271,1.024,-.719, -.541,1.107,-.061,
               -.967,-.082,-.29, .17,-.08,.98]
        reach = [-.09,.765,-.047,19, -23,40,7,11, -.238,1.029,-.613, -.532,1.134,-.018,
                 -.97,-.139,-.068, .234,-.216,.981]
        net = [-.125,.76,-.114,12, -25,29,8,5, -.316,1.047,-.764, -.547,1.111,-.045,
               -.928,.029,-.316, .093,-.239,.97]
        rise = [-.099,.788,-.081,12, -22,27,6,4, -.231,1.131,-.705, -.535,1.086,-.069,
                -.85,.334,-.278, .121,-.16,.98]
        drop = [-.112,.732,-.013,23, -27,50,9,15, -.208,.969,-.518, -.535,1.103,.069,
                -.72,-.61,.232, .34,-.27,.96]
        lift = [-.102,.796,-.118,8, -22,21,5,5, -.186,1.228,-.799, -.548,1.078,-.044,
                -.708,.55,-.435, .071,.025,.98]
        stop = [-.072,.83,-.127,1, -17,8,1,-1, -.046,1.336,-.748, -.52,1.063,-.14,
                -.52,.846,-.183, .111,.106,.986]
        cut = [-.124,.752,-.138,7, -27,24,6,4, -.224,.956,-.764, -.591,1.113,-.018,
               -.63,-.47,-.627, .05,.17,.899]
        finish = [-.107,.762,-.106,6, -25,18,6,4, -.126,.938,-.706, -.551,1.067,-.072,
                  -.576,-.47,-.594, .184,.153,.94]
    else:
        prep = [.078,.798,.075,-14, -22,-26,-6,-13, .545,1.093,-.303, -.305,1.134,-.42,
                .906,.404,.055, -.156,-.137,.98]
        hit = [.103,.77,-.061,4, -25,4,-7,-10, .423,1.052,-.673, -.414,1.092,-.348,
               .785,-.111,-.531, .32,-.26,.92]
        reach = [.108,.768,-.022,-6, -25,-8,-8,-11, .495,1.022,-.548, -.41,1.142,-.293,
                 .867,-.155,-.423, .232,-.29,.92]
        net = [.133,.758,-.115,10, -27,13,-7,-5, .385,1.083,-.749, -.516,1.104,-.177,
               .746,-.031,-.63, .37,-.30,.93]
        rise = [.095,.794,-.078,8, -21,13,-4,-4, .399,1.157,-.637, -.445,1.081,-.251,
                .63,.319,-.635, .34,-.21,.95]
        drop = [.137,.735,.025,-13, -26,-25,-13,-14, .583,.947,-.275, -.391,1.145,-.308,
                .792,-.571,.142, -.29,-.126,.93]
        lift = [.077,.794,-.12,16, -21,24,-1,-2, .283,1.209,-.81, -.491,1.116,-.178,
                .402,.541,-.748, .49,.193,.82]
        stop = [.025,.841,-.136,20, -17,33,4,3, .108,1.35,-.799, -.537,1.102,-.111,
                .087,.87,-.43, .56,.171,.85]
        cut = [.108,.767,-.124,17, -30,25,-8,-5, .286,.984,-.749, -.514,1.102,-.115,
               .451,-.48,-.741, .52,.08,.83]
        finish = [.064,.761,-.137,18, -28,31,-5,0, .202,.926,-.756, -.526,1.096,-.083,
                  .185,-.592,-.774, .556,.09,.882]
    # Separate torso loading and counterbalance for each stroke while
    # retaining the same measured bed centre and the input's reach.
    if action=='Net':
        hit[11:14] = [-.567,1.13,.025] if left else [-.51,1.093,-.205]
        if not left:
            rise[8:11] = [.428,1.127,-.608]
            rise[14:17] = [.824,.127,-.474]
        return [(7,reach),(10,hit),(13,net),(16,rise)]
    if action=='Lift':
        hit[1] -= .024
        hit[3] += 3 if left else -5
        hit[5] += 6 if left else -7
        hit[11:14] = [-.495,1.034,.03] if left else [-.355,1.162,-.39]
        return [(5,prep),(10,drop),(14,hit),(18,lift),(22,stop),(28,rise)]
    # The net interception checks sharply. The side smash loads higher,
    # carries further across the front and needs an extra recovery step.
    if action=='Kill':
        hit[2] -= .009 if left else .021
        hit[4] -= 1 if left else 4
        hit[11:14] = [-.578,1.01,.062] if left else [-.56,1.015,-.145]
        return [(5,prep),(10,hit),(13,cut),(16,finish),(21,rise)]
    hit[1] += .024
    hit[4] -= 1
    hit[5] += 2 if left else 7
    hit[11:14] = [-.534,1.166,-.042] if left else [-.512,1.154,-.192]
    attack = prep.copy()
    attack[9] += .14
    attack[15] += .28
    return [(5,attack),(10,hit),(13,cut),(18,finish),(26,reach),(32,rise)]


# Keyboard, controller and opponent use the same overhead sequence from
# neutral, with a shorter throw and a pivot around the back toe.
CLIPS['Overhead'] = [(0,READY),
                     *zip((3,6,8,11,14,18,22,29),(v for _,v in overhead_keys(True)[:-1]),strict=True),
                     (39,READY)]
SWINGS, SWING_CONTACTS = {}, {}
for attack in (False, True):
    for stance in ('Low','High'):
        for direction in ('Left','Right','Up'):
            guard = 'Guard'+stance+direction
            variants = ('Kill' if stance=='Low' else 'Smash',) if attack else (
                ('Drive','Clear') if direction=='Up' else ('Net','Lift'))
            for action in variants:
                high_arc = direction=='Up' and action in ('Smash','Clear')
                if high_arc:
                    keys = overhead_keys(action=='Smash')
                elif direction=='Up':
                    keys = push_keys(attack)
                else:
                    keys = side_keys(direction=='Left',action)
                end = dict(Net=25,Lift=36,Drive=24,Clear=41,Kill=26,Smash=46 if high_arc else 40)[action]
                name = stance+direction+action
                SWING_CONTACTS[name] = 14 if high_arc or action=='Lift' else 10
                SWINGS[name] = guard, [(0,GUARDS[guard]), *keys, (end,GUARDS[guard])]


def swing_clock(path, hit, peak, soft):
    """Change the sampling clock, never the poses or the contact marker.

    Use racket travel as well as time so an unloaded recovery cannot
    accidentally outrun the strike. A small time term keeps the elbow
    and the turning body moving while the racket pauses at the top.
    """
    u = np.arange(len(path))/4
    length = np.linalg.norm(np.diff(path, axis=0),axis=1)
    # Braking into a reversal takes time even when the racket head has
    # little distance to travel. Look one frame either side of each
    # sub-sample so a check at the opposite hip cannot snap back.
    bed = np.asarray(path)[:,:3]
    delta = bed[4:]-bed[:-4]
    tangent = delta/np.maximum(np.linalg.norm(delta,axis=1,keepdims=True),1e-6)
    turn = np.linalg.norm(tangent[4:]-tangent[:-4],axis=1)
    turn = np.pad(turn,(4,3))
    turn[:4*(hit+2)] = 0
    # Net shots already ease into the contact; keep their small push soft.
    if not soft:
        length += .040*turn**2
    s = np.r_[0.,np.cumsum(length+.012)]
    clock = []
    for start,end in ((0,hit),(hit,len(path)//4)):
        t = np.arange(start,end)+.5
        l,r = start*4,end*4
        # The racket carries on after contact. Recover through the elbow
        # more slowly, easing into the stance without a dead frame.
        width = 1.42 if start==0 else 2.15
        through = np.exp(-((t-hit)/width)**2)
        phase = (t-start)/(end-start)
        recovery = np.sin(pi*phase)
        if start==hit and not soft:
            recovery = (1-through)*np.sin(.5*pi*np.minimum(1,(1-phase)/.34))
        reach = s[r]-s[l]
        burst = min(peak/FPS+.06,.86*reach/through.sum())
        speed = burst*through + recovery*((reach-burst*through.sum())/recovery.sum())
        mapped = np.interp(s[l]+np.cumsum(speed),s,u)
        clock.extend([float(start),*mapped[:-1]])
    return clock+[u[-1]]


def release_racket(world, name, f, hit, end):
    """Time the forearm roll before the hand catches up to the stroke.

    Work about the elbow-to-wrist line and the wrist pivot, never about
    the head of the racket. The socket travels rigidly with the palm.
    """
    if f <= 0 or f >= end:
        return
    left = 'Left' in name
    soft = name.endswith('Net')
    lift = name.endswith('Lift')
    high = name.endswith(('UpSmash','Clear'))
    # Degrees of roll, flexion and deviation. The high point of a lift
    # follows the hand. A net hold has almost no snap.
    if soft:
        roll, flex, deviation = 8, 3, 3
    elif lift:
        roll, flex, deviation = 26, 10, 14
    elif high:
        roll, flex, deviation = (29,16,6) if name.endswith('Smash') else (21,10,4)
    else:
        roll, flex, deviation = 19, 9, -6
    side = -1 if left else 1
    phase = f-hit
    def pulse(t, width):
        u = min(1,max(0,t/width))
        return sin(pi*u)**2
    # Leading axial rotation and delayed hand release. Do not move the
    # racket at the marker. The backswing and follow-through lobes have
    # opposite signs about the same local axes.
    load = pulse(-phase, min(hit,8))
    carry = pulse(phase,min(end-hit,10))
    angle = side*radians(roll)*(pulse(phase+2,11)-pulse(2-phase,9))
    wrist = world['RightHand'].translation
    forearm = world['RightLowerArm']
    axis = wrist-forearm.translation
    world['RightLowerArm'] = forearm @ M.Rotation(-angle,4,'Y')
    hand = world['RightHand']
    lag = load-.64*carry
    local = M.Rotation(radians(flex)*lag,4,'X') @ M.Rotation(-side*radians(deviation)*lag,4,'Z')
    grip = M.Rotation(-.26*side*radians(roll)*lag,4,axis) @ hand @ local
    grip.translation = wrist
    world['RacketSocket'] = grip @ hand.inverted() @ world['RacketSocket']
    world['RightHand'] = grip


def swing_frames(name, guard, keys, small, parents):
    # Cubic interpolation of joint-local translations and unit quaternions.
    # Keep the signs continuous and solve the knees again after moving the
    # hips, so a diagonal backhand does not pull the player's heels along.
    stance = None if guard is None else (SWITCH_FRAMES if guard.startswith('GuardHigh') else 0)
    initial = GUARDS[guard] if guard else READY
    scale = .932 if small else 1.
    hit = SWING_CONTACTS[name] if guard else STROKES[name][0]
    controls = []
    for f,p in keys:
        pose = p.copy()
        if small and name.endswith('Clear') and f==hit:
            # Only the hand scales with the athlete. Account for the full
            # length shaft when preserving the smaller rig's contact point.
            # Shift through the front leg to keep the elbow off full lock.
            pose[0] += .014
            pose[2] -= .022
            residual = .462*(1/scale-1)
            pose[8:11] = V(pose[8:11])+residual*(V(OVERHEAD_SHAFT).normalized()-V(pose[14:17]).normalized())
        if guard and p is not initial:
            pose[3] = .66*p[3]+.34*initial[3]
        world,_ = rig(pose,small,stance,guard if p is initial else None,stroke=p is not initial)
        local = np.asarray([t+q for t,q in local_poses(world,parents)])
        if controls:
            reverse = np.sum(local[:,3:]*controls[-1][1][:,3:],axis=1)<0
            local[reverse,3:] *= -1
        controls.append((f,local))
    def evaluate(f):
        i = next(i for i,(t,_) in enumerate(controls) if i>0 and t>=f)
        ta,a = controls[max(0,i-2)]
        tb,b = controls[i-1]
        tc,c = controls[i]
        td,d = controls[min(i+1,len(controls)-1)]
        u = (f-tb)/(tc-tb)
        local = b + (c-b)*u*u*(3-2*u)
        if ta!=tb: local += (c-a)*u*(1-u)**2*(tc-tb)/(tc-ta)
        if td!=tc: local -= (d-b)*u*u*(1-u)*(tc-tb)/(td-tb)
        world = {}
        for (joint,parent),values in zip(parents.items(),local):
            q = Quaternion((values[6],*values[3:6])).normalized()
            m = q.to_matrix().to_4x4()
            m.translation = V(values[:3])
            world[joint] = world[parent] @ m if parent else m
        if guard:
            release_racket(world,name,f,hit,keys[-1][0])
        # Cubic interpolation can overshoot the wrist constraint between
        # poses. Correct it about the wrist, carrying the rigid socket.
        hand = world['RightHand']
        shaft = limit_grip(hand,world['RightLowerArm'].translation)
        if shaft is not hand:
            world['RacketSocket'] = shaft @ hand.inverted() @ world['RacketSocket']
            world['RightHand'] = shaft
        return world

    speeds = dict(Net=9,Lift=15,Clear=23,Drive=17,Smash=26 if 'Up' in name else 15,Kill=15)
    peak = next((v for k,v in speeds.items() if name.endswith(k)),24)
    path = []
    for i in range(4*keys[-1][0]+1):
        pose = evaluate(i/4)
        socket = pose['RacketSocket']
        # Include both elbows and the face normal: rotating the racket on
        # a stationary wrist must still consume time.
        palm = pose['RightLowerArm'].to_3x3().transposed() @ pose['RightHand'].to_3x3()
        wrist_weight = .2 if name.endswith('Clear') else .13
        path.append([*(socket @ V((0,.462,0))), *(wrist_weight*palm.col[1]), *(wrist_weight*palm.col[2]),
                     *(.20*socket.to_3x3().col[2]),
                     *(.4*pose['RightLowerArm'].translation), *(.65*pose['LeftLowerArm'].translation),
                     *(.45*pose['LeftHand'].translation),
                     *(.105*pose['RightLowerArm'].to_3x3().col[0])])
    result = []
    for t in swing_clock(path,hit,peak,name.endswith('Net')):
        world = evaluate(t)
        hips = world['Hips'].copy()
        hips.translation /= scale
        for side,s in SIDES:
            if guard:
                sole = stance_shoe(side,stance)
            else:
                pivot = sin(pi*min(t,23)/23)**2
                sole = shoe(side,(0,0,.32*pivot,.79*pivot))
            thigh,shin = leg(hips,sole,s,bool(guard))
            for suffix,m in zip(('UpperLeg','LowerLeg','Foot'),(thigh,shin,sole)):
                m.translation *= scale
                world[side+suffix] = m
            world[side+'Toes'] = sole @ transform((0,-.053*scale,-.128*scale))
        result.append(world)
    return result


class Body:
    """Test dummy and court kit in the original seven body slots, followed by the five racket slots."""
    def __init__(self, small):
        self.small = small
        self.bones, self.parents = rig(READY, small)
        self.clip_parents = self.parents.copy()
        self.scale = .932 if small else 1
        # Part numbers and names are referenced by the saved scene. Keep their
        # order independent of the order in which the surfaces are generated.
        self.palette = {
            'Lining': ('#152541' if small else '#292630', .83, 0),
            'Joint': ('#303338', .46, .16),    # flexible neck and hinge barrels
            'Kit': ('#23539c' if small else '#c64029', .82, 0),
            'Trim': ('#44b5d6' if small else '#f87a3e', .79, 0),
            'Chalk': ('#f2f3ee', .74, 0),
            'Shell': ('#ffca0b', .39, 0),      # moulded dummy shell
            'Glass': ('#101216', .5, .06)      # insets and registration marks
        }
        self.parts = {name: ([],[],[],[],[]) for name in self.palette}

    def append(self, bone, mat, points, normals, triangles, blend=None):
        positions, ns, joints, weights, indices = self.parts.setdefault(mat, ([],[],[],[],[]))
        offset = len(positions)
        matrix = self.bones[bone]
        rot = matrix.to_3x3()
        unit = 1 if bone == 'RacketSocket' else self.scale
        primary = list(self.bones).index(bone)
        for point, n in zip(points, normals):
            positions.append(tuple(matrix @ (V(point)*unit)))
            ns.append(tuple((rot @ V(n)).normalized()))
            other, alpha = next(blend) if blend is not None else (None, 0)
            secondary = list(self.bones).index(other) if alpha else 0
            if alpha == 1:
                joints.append((secondary,0,0,0))
                weights.append((1,0,0,0))
            else:
                joints.append((primary,secondary,0,0))
                weights.append((1-alpha,alpha,0,0))
        indices.extend(offset+i for i in triangles)

    def loft(self, bone, mat, rows, segments=20, at=None, contour=None, skin=None):
        """Elliptic rings, bottom to top. Optional offsets along Z then X."""
        at = M.Identity(4) if at is None else at
        rings = []
        for h,(y,rx,rz,*offsets) in enumerate(rows):
            z,x = (offsets+[0,0])[:2]
            ring = []
            for j in range(segments):
                a = tau*j/segments
                point = V((x+rx*sin(a),y,z-rz*cos(a)))
                if contour:
                    contour(h,a,point)
                ring.append(at @ point)
            rings.append(ring)
        normals = []
        for i,row in enumerate(rings):
            for j,q in enumerate(row):
                tangent = row[(j+1)%segments]-row[j-1]
                across = (q-rings[max(i-1,0)][j]).normalized() + (rings[min(len(rows)-1,i+1)][j]-q).normalized()
                normals.append(across.cross(tangent).normalized())
        points = [p for row in rings for p in row]
        # Split after calculating normals, so the dyed panels join smoothly.
        groups = defaultdict(list)
        for i in range(len(rows)-1):
            for j in range(segments):
                name = mat if isinstance(mat,str) else mat(i,j)
                a,b = i*segments+j, i*segments+(j+1)%segments
                groups[name].extend([a,a+segments,b+segments, a,b+segments,b])
        for top in (False,True):
            i = len(rows)-2 if top else 0
            name = mat if isinstance(mat,str) else mat(i,0)
            off = (len(rows)-1)*segments if top else 0
            for j in range(1,segments-1):
                groups[name].extend((off,off+j+1,off+j) if top else (off,off+j,off+j+1))
        for name,tris in groups.items():
            remap = {idx:k for k,idx in enumerate(dict.fromkeys(tris))}
            self.append(bone, name, (points[idx] for idx in remap),
                        (normals[idx] for idx in remap), (remap[idx] for idx in tris),
                        (skin[idx//segments] for idx in remap) if skin else None)
        return rings

    def oval(self,bone,mat,xyz,radii,segments=16,angles=(0,0,0)):
        x,y,z = radii
        rows = [(y*sin(a),x*cos(a),z*cos(a)) for a in np.linspace(-1.53,1.53,9)]
        self.loft(bone,mat,rows,segments,transform(xyz,*angles))

    def relative(self,bone,source):
        """Map unscaled design coordinates from source into bone space."""
        m = self.bones[bone].inverted() @ self.bones[source]
        m.translation /= self.scale
        return m

    def torso(self):
        small = self.small
        w = .90 if small else 1.
        # Jersey drapes outside the waistband. The lower rings move with the
        # spine, with a small fold above the bottom seam and a narrow neck rib.
        hips = self.relative('Chest','Hips')
        neck = self.relative('Chest','Neck')
        tuck = [1,1,1,.92,.66,.3,.08]
        hemline = [.022,.027,.045,.069,.093,.117,.159]

        def cut(i,a,p):
            if i < 7:
                ripple = sin(a*5+.34*i)+.56*cos(9*a-.6*i)
                p.z -= .0028*ripple*cos(a)
                p.x += .0035*ripple*sin(a)
                p.y += .003*sin(3*a-.75*i)+.008*sin(a)**2
                hem = V((p.x+.005*sin(a), hemline[i]+.005*cos(a)+.003*sin(3*a-.4*i),
                         p.z+.008-.006*cos(a)))
                p.xyz = p.lerp(hips @ hem,tuck[i])
            if i>=23:
                p.xyz = neck @ p
            elif i >= 18:
                p.y -= .042*max(0,cos(a))**4 * min(1,(i-17)/2)
                if i==18:
                    p.y -= .016*abs(sin(a))**2
            if 7 <= i <= 13:
                # Split the diagonal into tapered bands on the front only.
                shift = (.063*sin(a)+.012*abs(sin(a)))*min(1,max(0,.67+cos(a)))
                p.y += shift*(1 if i>7 else .72)
                # The cut follows the rib cage on both sides of the print.
                t = (p.y+.100)/.217
                p.x = (.164+.029*t)*w*sin(a)
                p.z = -(.112+.009*t)*cos(a)
                p.z -= (.012 if small else .003)*max(0,cos(a))**2*sin(pi*t)
            if 2 <= i <= 7:
                p.x *= 1 - (.044 if small else .012)*sin((i-2)*pi/5)

        def dye(i,j):
            if i>=22:
                return 'Joint'
            if i==19:
                return 'Chalk'
            if i in (0,20,21):
                return 'Lining'
            if j in (7,8,23,24) and i<17:
                return 'Lining'
            if j in (6,9,22,25) and 2<=i<16:
                return 'Trim'
            if j<7 or j>=25:
                if i in (8,11):
                    return 'Trim'
                if i==12 or (i==9 and j<5):
                    return 'Chalk'
            if i==18:
                return 'Lining'
            return 'Kit'

        rows = [(-.256,.180,.128),(-.251,.182,.129),(-.235,.180,.127),
                (-.201,.174,.119),(-.171,.177,.121),(-.143,.169,.116),
                (-.100,.164,.112),(-.048,.170,.111),(-.026,.173,.111),
                (-.016,.175,.112),(-.011,.175,.113),(.002,.177,.114),
                (.029,.180,.117),(.035,.181,.118),(.117,.193,.121),
                (.145,.200,.115),(.163,.203,.111),(.195,.196,.101),
                (.23,.176,.089),(.258,.089,.076),(.259,.083,.071),
                (.266,.073,.063),(.265,.069,.061),
                (.005,.049,.048),(.043,.044,.044),(.079,.046,.044),(.099,.047,.044)]
        skin = [('Spine', min(1,max(0,(.022-y)/.166))) for y,_,_ in rows]
        skin[:7] = [('Hips',t) for t in tuck]
        skin[23:] = [('Neck',t) for t in (.12,.64,1,1)]
        cloth = self.loft('Chest',dye,[(y,x*(w if i>=6 else .98 if small else 1),z)
                                       for i,(y,x,z) in enumerate(rows)],
                          32,contour=cut,skin=skin)
        self.print_kit(cloth)
        self.loft('Neck',lambda i,j: 'Glass' if i%2 else 'Joint',
                  [(i*.008,.046+.004*(i%2),.046+.004*(i%2)) for i in range(9)],20)

    def print_kit(self,cloth):
        """Fit the chest crest and squad numbers to the curved cloth surface."""
        def surface(x,y,back):
            angle = (pi if back else 0)-x/.19
            u = angle*len(cloth[0])/tau
            j = int(u//1)
            def sample(row):
                return row[j].lerp(row[j+1],u-j)
            lo = sample(cloth[7])
            for row in cloth[8:19]:
                hi = sample(row)
                if hi.y>=y:
                    p = lo.lerp(hi,(y-lo.y)/(hi.y-lo.y))
                    n = V((sin(angle),0,-cos(angle)))
                    return p+n*.002,n
                lo = hi
            raise ValueError('Print outside shirt front')

        def band(x,y,width,height,lean=0,back=True,mat='Chalk'):
            points,normals,indices = [],[],[]
            nx,ny = 1+int(width/.010),1+int(height/.012)
            for j in range(ny+1):
                for i in range(nx+1):
                    p,n = surface(x+width*i/nx+lean*j/ny,y+height*j/ny,back)
                    points.append(p)
                    normals.append(n)
                    if i and j:
                        b = len(points)-1
                        indices.extend([b-nx-2,b-nx-1,b, b-nx-2,b,b-1])
            self.append('Chest',mat,points,normals,indices)

        # A feathered shuttle crest opposite the short team bars.
        for i in (-1,0,1):
            band(.082+.009*i,.145,.007,.022,.006*i,False)
        band(.074,.135,.023,.007,0,False)
        for i in range(3):
            band(-.103+.012*i,.14,.008,.010+.006*i,.007,False)
        # Angular court numerals 01 and 02, just below the back yoke.
        def digit(x,value):
            if value==1:
                band(x+.024,.047,.019,.126)
                band(x+.002,.141,.021,.032,.022)
                return
            for y in (.047,.155):
                band(x,y,.068,.018)
            if value==0:
                for dx in (0,.050):
                    band(x+dx,.065,.018,.090)
            else:
                band(x+.050,.119,.018,.036)
                band(x,.101,.068,.018)
                band(x,.065,.018,.036)
        digit(-.077,0)
        digit(.009,2 if self.small else 1)
        band(-.031,.19,.062,.007,mat='Trim')

    def target(self,bone,center,normal,radius):
        """Flush, four-quadrant registration target on a rigid shell."""
        mount = frame(center,normal,(0,1,0))
        def print_sector(i,j):
            if i<2:
                return 'Glass'
            return 'Chalk' if j//6%2 else 'Glass'
        self.loft(bone,print_sector,[(h*radius,r*radius,r*radius) for h,r in [
            (-.28,.96),(0,1),(.05,.91),(.06,.03)]],24,at=mount)

    def head(self):
        # Single-piece moulded head, with shallow, unpainted facial relief.
        small = self.small
        w = .96 if small else 1.
        rows = [(-.016,.019,.026,-.065),(-.009,.036,.040,-.055),
                (.003,.050,.056,-.039),(.018,.061,.068,-.029),
                (.026,.064,.073,-.025),(.029,.065,.073,-.024),
                (.033,.066,.076,-.023),
                (.04,.068,.078,-.019),(.048,.070,.081,-.016),
                (.056,.072,.086,-.012),(.069,.075,.09,-.009),
                (.081,.076,.093,-.004),(.085,.076,.093,-.004),(.089,.076,.094,-.003),
                (.099,.076,.096,-.003),(.11,.077,.097,-.002),
                (.131,.078,.096,0),(.151,.076,.092,.001),
                (.170,.067,.081,.003),(.187,.048,.063,.001),
                (.196,.03,.04,0),(.199,.012,.018,0)]

        def sculpt(i,a,p):
            if cos(a) < 0:
                return
            # Flatten the midface, leaving a recessed orbit under the brow.
            x,y = abs(p.x),p.y
            p.z -= .016*sin(a)**2*cos(a)
            p.z += .006*exp(-((x-.031)/.017)**2-((y-.086)/.012)**2)
            p.z -= .004*exp(-((x-.032)/.023)**2-((y-.067)/.016)**2)
            p.z -= (.017 if small else .020)*exp(-(x/.011)**2-((y-.055)/.012)**2)
            p.z -= .010*exp(-(x/.009)**2-((y-.075)/.024)**2)
            p.z -= .004*exp(-((x-.031)/.021)**2-((y-.1)/.007)**2)
            p.z -= .004*exp(-((x-.031)/.015)**2-((y-.081)/.004)**2)
            p.z += .002*exp(-((x-.031)/.018)**2-((y-.088)/.005)**2)
            if i in (4,5,6):
                p.z += (.0015 if i==5 else -.003)*exp(-(x/.021)**4)
        self.loft('Head','Shell',[(y,x*w,z,d) for y,x,z,d in rows],48,contour=sculpt)

        for side,s in SIDES:
            self.target('Head',(s*.077*w,.102,-.004),(s,0,-.10),.028)
        self.target('Head',(0,.105,.096),(0,0,1),.024)

    def hinge(self,upper,lower,r):
        # Pivot around the flexion axis. The shell ends are rigidly skinned
        # to their respective segments, leaving the recessed pin exposed.
        origin = self.relative(upper,lower).translation
        def barrel(i,j):
            return 'Glass' if i in (0,1,3,7,9,10) else 'Joint'
        cross = [(-1.04,.30),(-1.07,.36),(-1.06,.57),(-1.01,.65),
                 (-.98,.81),(-.75,.97),(.75,.97),(.98,.81),
                 (1.01,.65),(1.06,.57),(1.07,.36),(1.04,.30)]
        self.loft(upper,barrel,[(x*r,d*r,d*r) for x,d in cross],16,
                  at=transform(origin,z=-90))
        for bone,y in [(upper,origin.y),(lower,0)]:
            d = r if bone==upper else -r
            rows = [(y+t*d,r*u,r*u) for t,u in [(0,.71),(.94,.76),(1.3,.64)]]
            self.loft(bone,'Joint',rows if d>0 else rows[::-1],12)

    def sleeve(self,side,s):
        # Fit the outer ring to the arm. The inner ring disappears into
        # the jersey and follows the clavicle when the racket goes overhead.
        small = self.small
        upper,shoulder = side+'UpperArm',side+'Shoulder'
        space = self.relative(upper,'Chest')
        back = space.to_3x3() @ V((0,0,1))
        at = frame((0,0,0),V((0,1,0)),back)
        hem = -.138 if small else -.162
        w = .92 if small else 1
        rows = [(hem,.064,.065),(hem+.005,.067,.068),(hem+.010,.067,.068),
                (hem+.025,.067,.069),(-.082,.070,.074),(-.034,.074,.078),
                (-.006,.072,.080),(.021,.066,.075),(.044,.054,.064),(.057,.030,.038)]
        shares = [0,0,0,0,0,.035,.16,.38,.74,1]
        def cap(i,a,p):
            p.xyz = at @ p
            if i>=5:
                x = (.177 if small else .20) - (.012+.080*shares[i])
                seam = V((s*x,.182+s*.067*sin(a),-.074*cos(a)))
                p.xyz = p.lerp(space @ seam,shares[i])
        def panel(i,j):
            outer = j if s==1 else 19-j
            if i==1 or (outer==1 and 3<=i<=6):
                return 'Chalk'
            if i in (0,2,7,8) or (2<=outer<=7 and i>2):
                return 'Lining'
            if i==3 or outer in (0,8):
                return 'Trim'
            return 'Kit'
        # Interior of the sleeve cap keeps the shoulder round at full extension.
        self.oval(upper,'Lining',(0,0,0),(.046*w,.044*w,.052*w),16)
        self.loft(upper,panel,[(y,w*x,w*z) for y,x,z in rows],20,
                  contour=cap,skin=[(shoulder,t) for t in shares])

    def arms(self,side,s):
        upper,lower,hand = (side+name for name in ('UpperArm','LowerArm','Hand'))
        w = .90 if self.small else 1
        self.hinge(upper,lower,.036*w)
        self.loft(upper,'Shell',[(y,w*x,w*z) for y,x,z in [
            (-.286,.030,.031),(-.282,.038,.039),(-.271,.039,.041),
            (-.196,.047,.050),(-.137,.050,.054),(-.075,.048,.049)]],16)
        self.loft(lower,'Shell',[(y,w*x,w*z) for y,x,z in [
            (-.261,.023,.022),(-.258,.029,.026),(-.245,.030,.027),
            (-.128,.038,.036),(-.073,.044,.043),(-.045,.042,.041),
            (-.039,.039,.038),(-.036,.029,.029)]],16)
        self.sleeve(side,s)
        if s>0:
            # Terry sweatband and stitched team stripe on the racket arm.
            self.loft(lower,lambda i,j: 'Kit' if i==2 else 'Chalk',
                      [(y,x*w,z*w) for y,x,z in [(-.253,.030,.026),(-.25,.035,.031),
                       (-.244,.036,.031),(-.24,.036,.031),(-.213,.037,.033),
                       (-.21,.036,.032),(-.208,.031,.027)]],16)
        self.loft(lower,'Joint',[(-.284,.019,.019),(-.269,.024,.023),
                                (-.266,.026,.025),(-.252,.023,.021)],14)
        # Keep the racket socket centred in the curled fingers.
        self.oval(hand,'Joint',(0,0,-.005),(.027*w,.026*w,.031),12)
        if s > 0:
            self.oval(hand,'Shell',(.009,0,-.042),(.027,.043,.038),14)
            # Runtime grip pressure rotates only these pads. Keep the socket
            # and all existing joint indices, clip channels and markers intact.
            def digit(name, pivot, mat, center, radii, segments, angles=(0,0,0)):
                self.parents[name] = hand
                self.bones[name] = self.bones[hand] @ M.Translation(V(pivot)*self.scale)
                self.oval(name,mat,V(center)-V(pivot),radii,segments,angles)
            for i, name in enumerate(('RightIndex','RightMiddle','RightRing','RightLittle')):
                y = .030-.019*i
                digit(name,(.025,y,-.068),'Joint',(.003,y,-.075),(.029-i*.001,.0105,.014),10)
            digit('RightThumb',(-.014,.031,-.046),'Shell',(-.020,.018,-.061),(.012,.031,.015),12,(44,0,-23))
        else:
            self.oval(hand,'Shell',(0,0,-.049),(.020*w,.039*w,.054),14)
            for i,length in enumerate((.039,.043,.04,.033)):
                center = (.009,(.028-.0185*i)*w,-.075-length)
                finger = transform(center,-90+(1.5-i)*5,-15-i*2)
                self.loft(hand,'Joint',[(-length,.007,.007*w),(-length+.006,.009,.009*w),
                          (.002,.009,.009*w),(length-.006,.008,.008*w),
                          (length,.006,.006*w),(length+.002,.003,.003*w)],10,at=finger)
            self.oval(hand,'Shell',(.022,.022,-.060),(.011,.013,.036),10,(22,-27,0))

    def short_length(self):
        return .211 if self.small else .25

    def shorts(self):
        """Join both leg openings to the same seat and waistband.

        Each top arc has eighteen outer edges and six along the inseam.
        Share those six edges and compute normals before splitting the trim.
        """
        points, weights, faces = [], [], []
        def vertex(p,bone='Hips',amount=0):
            points.append(p)
            weights.append((bone,amount))
            return len(points)-1

        def stitch(a,b,s,hem=False):
            for i in range(len(b)-1):
                quad = [a[i],b[i],b[i+1],a[i+1]]
                mat = 'Lining'
                if i in (8,9):
                    mat = 'Kit'
                elif i==7:
                    mat = 'Chalk'
                elif hem:
                    mat = 'Trim'
                faces.append((mat,quad if s>0 else quad[::-1]))

        waist = []
        for h,w,d,lift in [(-.064,.207,.128,.051),(-.026,.189,.125,.030),
                           (.010,.174,.115,.013),(.056,.162,.106,0)]:
            arc = []
            for i in range(36):
                x,z = sin(i*pi/18),cos(i*pi/18)
                y = h + lift*x*x
                arc.append(vertex(V((w*x,y,.008-d*z*(1+.14*x*x)))))
            waist.append(arc)
        crotch = [vertex(V((0,-.064-.049*sin(i*pi/6),.008+.126*cos(i*pi/6))))
                  for i in range(1,6)]
        hem = -self.short_length()
        for side,s in SIDES:
            upper = side+'UpperLeg'
            leg = self.relative('Hips',upper)
            axis = frame(leg.translation,leg.to_3x3().col[1],(0,0,1))
            arcs = [[row[s*i] for i in range(19)] for row in waist]
            seam = arcs[0]+crotch
            last = None
            for h,w,d,t in [(hem+.012,.068,.075,0),(hem,.093,.101,0),
                            (hem+.006,.097,.106,0),
                            (hem+.021,.098,.108,.01),(hem+.034,.102,.12,.25),
                            (hem+.046,.102,.125,.52),(hem+.057,.10,.127,.8)]:
                ring = []
                for j in range(24):
                    a = (j-3)*tau/24
                    lift = .01*max(0,sin(a))**6
                    p = axis @ V((s*w*sin(a),h+lift,-d*cos(a)))
                    q = p.lerp(points[seam[j]],t)
                    q.z -= .011*cos(a)*sin(pi*t)
                    ring.append(vertex(q,upper,1-t))
                if last:
                    stitch(last,ring+[ring[0]],s,h==hem+.006)
                last = ring+[ring[0]]
            stitch(last,seam+[seam[0]],s)
            for a,b in zip(arcs,arcs[1:]):
                stitch(a,b,s)
        normals = [V((0,0,0)) for p in points]
        groups = defaultdict(list)
        for mat,(a,b,c,d) in faces:
            for i,j,k in ((a,b,c),(a,c,d)):
                n = (points[j]-points[i]).cross(points[k]-points[i]).normalized()
                for v in (i,j,k):
                    normals[v] += n
                    groups[mat].append(v)
        for mat,indices in groups.items():
            remap = {v:k for k,v in enumerate(dict.fromkeys(indices))}
            self.append('Hips',mat,(points[v] for v in remap),
                        (normals[v] for v in remap),(remap[v] for v in indices),
                        (weights[v] for v in remap))

    def legs(self,side,s):
        upper,lower,foot,toe = (side+name for name in ('UpperLeg','LowerLeg','Foot','Toes'))
        w = .96 if self.small else 1
        edge = .45-self.short_length()
        self.hinge(upper,lower,.049*w)
        self.loft(upper,'Shell',[(y-.45,x*w,z*w) for y,x,z in [
            (.046,.037,.039),(.050,.051,.054),(.061,.054,.058),
            (.127,.064,.069),(edge,.074,.08),(edge+.028,.062,.069)]],20)
        self.target(upper,(s*.019*w,-.322,-.067*w),(s*.32,-.15,-.94),.020*w)
        self.loft(lower,'Shell',[(y,x*w,z*w,d) for y,x,z,d in [
            (-.398,.029,.031,.004),(-.315,.033,.037,.004),(-.245,.041,.046,.009),
            (-.167,.054,.061,.013),(-.121,.054,.059,.010),(-.067,.048,.052,.002),
            (-.054,.047,.051,0),(-.05,.038,.041,0)]],20)
        # Mid-calf court socks, ribbed top and a single narrow team stripe.
        top = -.272 if self.small else -.312
        cuff = .041 if self.small else .037
        self.loft(lower,lambda i,j: 'Kit' if i==4 else 'Lining' if i==6 else 'Chalk',[
            (-.477,.034,.039),(-.434,.036,.04),(-.396,.033,.037,.003),
            (top-.031,cuff,.043,.005),(top-.021,cuff+.001,.044,.005),
            (top-.016,cuff+.001,.044,.005),(top-.004,cuff+.002,.045,.005),
            (top,cuff+.001,.044,.005),(top+.001,cuff-.003,.04,.005)],16)

        # Low-profile non-marking outsole, rounded toe, white upper and
        # contrasting heel counter. The contact patch stays at -88 mm.
        def shoe(i,a,p):
            p.x *= 1+.22*abs(cos(a))-.12*cos(a) if cos(a)<0 else 1+.69*abs(cos(a))**2
            if i < 6:
                p.y += .009*max(0,cos(a))**13
            if i > 7:
                p.y -= .007*sin(a)**2
            if 4<=i<=8:
                p.z += .009*(i-6)*sin(a)**2
        def panels(i,j):
            if i<=1:
                return 'Glass'
            if i==2 and 9<=j<=18:
                return 'Lining'
            if i==2 and 2<=j<=25:
                return 'Trim'
            if 5<=i<=7 and (11<=j<=16 or j in (i,27-i)):
                return 'Kit'
            if 5<=i<=7 and j in (i-1,28-i):
                return 'Trim'
            if i==9:
                return 'Lining'
            if 5<=i<=7 and j in (7,8,19,20):
                return 'Lining'
            return 'Chalk'
        self.loft(foot,panels,[
            (-.088,.045,.128,-.061),(-.085,.051,.14,-.063),
            (-.08,.052,.141,-.063),(-.072,.053,.142,-.063),
            (-.061,.053,.142,-.063),(-.056,.051,.140,-.063),
            (-.04,.05,.134,-.061),(-.027,.047,.117,-.05),
            (-.007,.045,.086,-.024),(.013,.044,.062,-.004),
            (.02,.043,.054,.002),(.022,.036,.040,.002)],28,contour=shoe)
        self.oval(toe,'Chalk',(0,.014,-.025),(.045,.012,.043),16,(12,0,0))
        for k in range(4):
            self.oval(foot,'Chalk',(0,.009-.009*k,-.072-.015*k),(.031,.0038,.0044),10,(5,-7*s,0))

    def build(self):
        self.torso()
        self.head()
        self.shorts()
        for side,s in SIDES:
            self.arms(side,s)
            self.legs(side,s)
        self.palette.update(gear.materials)
        if self.small:
            self.palette['Flame'] = ('#21f2ee', .48, .01)
        for name,(xyz,ns,indices) in gear.racket().items():
            self.append('RacketSocket',name,xyz,ns,indices)


def save(body, name):
    data = bytearray()
    views,accessors,primitives,materials,animations,nodes = [],[],[],[],[],[]
    bones,parents = body.bones,body.parents
    names = list(bones)

    def put(values, kind, dtype='f', bounds=False):
        a = np.array(values,dtype='<'+dtype)
        assert np.isfinite(a).all()
        v = dict(buffer=0,byteOffset=len(data),byteLength=a.nbytes)
        acc = dict(bufferView=len(views),count=len(a),type=kind,
                   componentType={'f':5126,'H':5123,'B':5121}[dtype])
        if bounds:
            acc.update(min=np.atleast_1d(a.min(axis=0)).tolist(),max=np.atleast_1d(a.max(axis=0)).tolist())
        data.extend(a.tobytes())
        data.extend(bytes(-len(data)%4))
        views.append(v)
        accessors.append(acc)
        return len(accessors)-1

    for mat,(xyz,ns,joints,weights,indices) in body.parts.items():
        color,rough,metal = body.palette[mat]
        def lin(c):
            v = c/255
            return ((v+.055)/1.055)**2.4 if v>.04045 else v/12.92
        pbr = dict(baseColorFactor=[lin(i) for i in bytes.fromhex(color[1:])]+[1],
                   metallicFactor=metal,roughnessFactor=rough)
        assert max(indices)<len(xyz)<65536 and len(indices)%3 == 0
        assert np.allclose(np.linalg.norm(ns,axis=1),1)
        assert np.allclose(np.sum(weights,axis=1),1)
        attrs = dict(POSITION=put(xyz,'VEC3',bounds=True),NORMAL=put(ns,'VEC3'),
                     JOINTS_0=put(joints,'VEC4','B'),WEIGHTS_0=put(weights,'VEC4'))
        primitives.append(dict(attributes=attrs,indices=put(indices,'SCALAR','H'),material=len(materials)))
        materials.append(dict(name=mat,pbrMetallicRoughness=pbr))

    for joint,(t,q) in zip(names,local_poses(bones,parents)):
        node = dict(name=joint,translation=t,rotation=q)
        children = [j for j,key in enumerate(names) if parents[key] == joint]
        if children:
            node.update(children=children)
        nodes.append(node)
    nodes.append(dict(name=name,mesh=0,skin=0))
    ibm = put([m.inverted().transposed() for m in bones.values()],'MAT4')

    bind = list(local_poses(bones,parents))
    for clip,poses in animations_for_player(body.small,body.clip_parents):
        samples = []
        racket = []
        for pose in poses:
            if clip in STROKES or clip in SWINGS:
                racket.append([pose['RacketSocket'] @ V((0,y,0)) for y in (.462,.595)])
            samples.append(list(local_poses(pose,parents)))
        if racket:
            hit = STROKES[clip][0] if clip in STROKES else SWING_CONTACTS[clip]
            velocity = np.gradient(np.array(racket), 1/FPS, axis=0)
            speed = np.linalg.norm(velocity, axis=2)
            peaks = speed.argmax(axis=0)
            if clip in STROKES:
                assert np.all(peaks == hit), (name, clip, 'contact / peak frames', hit, peaks)
            elif not clip.endswith('Net'):
                # A soft net shot brakes into the cork. Power strokes should
                # reach peak bed speed within one 60 Hz sample of contact.
                assert abs(peaks[0]-hit)<=1, (name, clip, hit, peaks)
            if clip.endswith(('Lift','Clear')):
                assert velocity[hit,0,1]>0, (name,clip,'missing upward stroke')
            if clip.endswith(('Smash','Kill','Overhead')):
                assert velocity[hit,0,1]<0, (name,clip,'missing downward stroke')
            print(name, clip, 'contact', racket[hit][0], 'centre / tip m/s', speed[hit])
        times = put(np.arange(len(samples))/FPS,'SCALAR',bounds=True)
        channels,samplers = [],[]
        for j in range(len(body.clip_parents)):
            for k,path in enumerate(('translation','rotation')):
                values = np.array([pose[j][k] for pose in samples])
                if k == 1:
                    for i in range(1,len(values)):
                        if np.dot(values[i-1],values[i]) < 0:
                            values[i] *= -1
                        assert np.dot(values[i-1],values[i]) > .91, (clip,i,names[j])
                if not clip.startswith('Switch'):
                    assert np.allclose(values[0], values[-1], atol=1e-6), (clip,names[j],path,'loop')
                # An unanimated channel falls back to the bind pose in glTF.
                # Constant rotations in the guards must survive export too.
                if np.max(np.abs(values-bind[j][k])) < .00001:
                    continue
                output = put(values,'VEC4' if k else 'VEC3')
                channels.append(dict(sampler=len(samplers),target=dict(node=j,path=path)))
                samplers.append(dict(input=times,output=output,interpolation='LINEAR'))
        animation = dict(name=clip,channels=channels,samplers=samplers)
        if clip in STROKES:
            animation['extras'] = dict(RacketContact=STROKES[clip][0]/FPS)
        if clip in SWING_CONTACTS:
            animation['extras'] = dict(RacketContact=SWING_CONTACTS[clip]/FPS)
        animations.append(animation)

    doc = dict(asset=dict(version='2.0',generator='Steer / Badminton players'),
        scene=0,scenes=[dict(name=name,nodes=[0,len(bones)])],nodes=nodes,accessors=accessors,
        bufferViews=views,buffers=[dict(byteLength=len(data))],materials=materials,
        meshes=[dict(name=name,primitives=primitives)],animations=animations,
        skins=[dict(name='Athlete',joints=list(range(len(bones))),skeleton=0,inverseBindMatrices=ibm)])
    head = json.dumps(doc,separators=(',',':')).encode()
    head += b' '*(-len(head)%4)
    output = struct.pack('<4sIII4s',b'glTF',2,len(head)+len(data)+28,len(head),b'JSON')+head
    output += struct.pack('<I4s',len(data),b'BIN\0')+data
    (DEST/(name+'.glb')).write_bytes(output)
    print(name,len(output),'bytes',sum(len(part[-1])//3 for part in body.parts.values()),'triangles')


if __name__ == '__main__':
    DEST.mkdir(parents=True,exist_ok=True)
    for variant in ('A','B'):
        player = Body(variant=='B')
        player.build()
        save(player,'Player_'+variant)
