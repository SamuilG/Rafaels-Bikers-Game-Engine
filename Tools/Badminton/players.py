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
        -27,6,-1,0,  .177,1.463,-.532, -.317,1.056,-.472,
        -.335,.941,.016, .47,.19,.86],
    'GuardLowLeft': LOW_GUARD[:4] + [
        -31,25,-3,4,  .018,1.161,-.604, -.349,.954,-.394,
        -.989,.090,-.13, -.15,-.34,.93],
    'GuardLowRight': LOW_GUARD[:4] + [
        -30,-6,1,-3, .509,1.024,-.418, -.263,1.055,-.519,
        .115,.981,-.157, -.06,.17,.98],
    'GuardHighUp': HIGH_GUARD[:4] + [
        -3,-54,5,-12, .58,1.578,.103, -.206,1.782,-.474,
        -.29,.934,.213, -.24,-.27,.93],
    'GuardHighLeft': HIGH_GUARD[:4] + [
        -12,-21,1,-4, .065,1.287,-.465, -.326,1.073,-.381,
        -.805,.582,-.115, -.07,.1,.985],
    'GuardHighRight': HIGH_GUARD[:4] + [
        -10,-46,0,-6, .526,1.011,-.049, -.173,1.249,-.521,
        .938,-.262,-.201, .28,.07,.96]
}
ELBOW = {
    'GuardLowUp': (.82,-.15,.43),
    'GuardLowLeft': (.60,-.51,.93),
    'GuardHighUp': (.74,-.38,.98),
    'GuardHighLeft': (1,-.52,.12),
}


def breathing(pose):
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
    # The counter-arm rises first. The elbow draws back and up as the
    # torso turns, then the hand leads and the racket folds over the top.
    'Overhead': [
        (0, READY),
        (4, [.027,.865,.069,-19, -7,-25,3,-12, .504,1.486,-.16, -.208,1.461,-.581, .368,.919,.044, -.19,.09,.95]),
        (8, [.074,.869,.052,-15, 3,-36,10,-22, .519,1.727,.139, -.174,1.56,-.537, .36,.832,.439, -.14,-.23,.896]),
        (11,[.033,.913,-.028,6, -6,4,11,-11, .308,1.815,-.33, -.411,1.249,-.405, .315,.936,-.17, -.07,.03,.996]),
        (15,[-.019,.883,-.097,17, -20,32,3,-1, .067,1.33,-.78, -.54,1.102,-.109, .526,.436,-.721, .59,.32,.77]),
        (20,[-.059,.815,-.098,15, -21,37,4,5, -.189,1.087,-.668, -.518,1.058,-.047, -.21,.865,-.34, .66,.19,.81]),
        (26,[-.02,.85,.02,0, -17,6,1,0, .133,1.07,-.543, -.407,1.054,-.287, -.112,.871,-.507, .477,.084,.885]),
        (32,READY)],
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
    **{name:breathing(pose) for name,pose in GUARDS.items()}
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
            elif clip == 'Overhead':
                rise = sin(pi*min(f,22)/22)**2
                pose.extend((0,0,.32*rise,.79*rise,rise))
            return pose


def leg(hips, sole, s, planted):
    hip = hips @ V((s*.098,0,0))
    ankle = sole.translation
    knee = sole.to_3x3() @ V((0,0,-1)) if planted else V((s*.42,0,-1))
    thigh, shin, foot = bend(hip, ankle, knee, .45,.458)
    assert (foot-ankle).length < .0001, 'Foot left the floor'
    return thigh, shin


def rig(p, small, stance=None, guard=None):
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

        clavicle = add(side+'Shoulder', 'Chest', chest @ transform((s*.074,.213,0)))
        shoulder = clavicle @ V((s*(.103 if small else .126), 0, .0))
        wrist = V(p[8:11] if s == 1 else p[11:14])
        pole = (.61+.46*wind, -1+.63*wind, .36+.41*wind) if s==1 else (-.61,-1,.36+.54*wind)
        if s==1 and guard in ELBOW:
            pole = ELBOW[guard]
        if s == 1 and rise:
            pole = (.61+.09*rise, -1+1.7*rise, .36+.88*rise)
        upper,lower,wrist = bend(shoulder, wrist, V(pole), .319,.278, soft=True)
        add(side+'UpperArm', side+'Shoulder', upper)
        if s == 1:
            hand = frame(wrist, p[14:17], p[17:20])
            # Split pronation between forearm and hand. Rotation about the
            # long axis leaves both elbow and wrist positions unchanged.
            shaft = lower.to_3x3().transposed() @ hand.to_3x3().col[1]
            twist = atan2(shaft.x, shaft.z) + radians(47)
            # Overhead pronation crosses the atan2 cut. Wrap *before*
            # distributing the rotation across the forearm and hand.
            if rise and twist > pi:
                twist -= tau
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
            upper = poses[3*f]
            steps.append(layer_guard(world,parents,upper,upper,0,(pose[3]-READY[3])*.32))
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
        yield name, swing_frames(guard,keys,small,parents)


# Direct strokes use the same feet and start/end pose as the selected guard.
# Keys describe load, contact and follow-through. For side strokes both
# weights pass the same contact point but the lift drops under the cork
# first and finishes much higher. Coordinates are model-space metres.
SWINGS = {}
SWING_CONTACTS = {}
for stance in ('Low','High'):
    for direction in ('Left','Right','Up'):
        guard = 'Guard'+stance+direction
        for heavy in (False,True):
            if direction=='Up':
                action = 'Clear' if heavy else 'Drive'
                if heavy:
                    load = CLIPS['Overhead'][2][1] + [0,0,.26,.6,.9]
                    hit = CLIPS['Overhead'][3][1] + [0,0,.32,.79,1.]
                    follow = CLIPS['Overhead'][4][1] + [0,0,.21,.50,.65]
                    finish = CLIPS['Overhead'][5][1]
                else:
                    load = [.05,.857,.083,-17, -9,-28,2,-8, .49,1.449,-.241, -.24,1.332,-.483,
                            .41,.886,.189, -.13,-.11,.99]
                    hit = [.045,.865,-.05,5, -14,11,1,-7, .306,1.342,-.692, -.389,1.181,-.336,
                           .26,.51,-.34, .23,.34,.91]
                    follow = [-.008,.869,-.075,14, -15,29,4,-2, .055,1.278,-.79, -.49,1.074,-.194,
                              -.42,.703,-.59, .29,.34,.85]
                    finish = CLIPS['Drive'][5][1]
            elif direction=='Left':
                action = 'Lift' if heavy else 'Net'
                load = [-.075,.778,.041,19, -22,43,7,15, -.156,1.038,-.484, -.529,1.155,.014,
                        -.946,-.28 if heavy else .11,.167, .18,-.19,.96]
                hit = [-.105,.774,-.075,15, -24,32,7,9, -.271,1.024,-.719, -.541,1.107,-.061,
                       -.967,-.082,-.29, .17,-.08,.98]
                follow = [-.094,.801,-.092,9, -20,23,5,2, -.193,1.24 if heavy else 1.081,-.782,
                          -.538,1.103,-.14, -.752,.79 if heavy else .245,-.49, .035,.08,.94]
                finish = CLIPS['Backhand'][5][1] if heavy else CLIPS['Backhand'][3][1]
            else:
                action = 'Lift' if heavy else 'Net'
                load = [.092,.771,.053,-15, -20,-28,-9,-15, .538,.987,-.252, -.26,1.096,-.401,
                        .927,-.36 if heavy else .09,.197, -.16,-.11,.97]
                hit = [.103,.77,-.061,4, -25,4,-7,-10, .423,1.052,-.673, -.414,1.092,-.348,
                       .785,-.111,-.531, .32,-.26,.92]
                follow = [.072,.802,-.082,12, -21,20,-3,-4, .214,1.264 if heavy else 1.08,-.795,
                          -.48,1.137,-.174, .383,.584 if heavy else .143,-.846, .54,.28,.83]
                finish = CLIPS['Drive'][5][1] if heavy else CLIPS['Low'][5][1]
            name = stance+direction+action
            contact = 14 if heavy else 10
            SWING_CONTACTS[name] = contact
            SWINGS[name] = guard, [
                (0,GUARDS[guard]), (contact-(4 if heavy else 5),load), (contact,hit),
                (contact+(4 if heavy else 5),follow), (26 if heavy else 20,finish),
                (41 if heavy else 30,GUARDS[guard])]


def swing_frames(guard, keys, small, parents):
    # Cubic interpolation of joint-local translations and unit quaternions.
    # Keep the signs continuous and solve the knees again after moving the
    # hips, so a diagonal backhand does not pull the player's heels along.
    stance = SWITCH_FRAMES if guard.startswith('GuardHigh') else 0
    scale = .932 if small else 1.
    controls = []
    for f,p in keys:
        pose = p.copy()
        if p is not GUARDS[guard]:
            pose[3] = .66*p[3]+.34*GUARDS[guard][3]
        world,_ = rig(pose,small,stance,guard if p is GUARDS[guard] else None)
        local = np.asarray([t+q for t,q in local_poses(world,parents)])
        if controls:
            reverse = np.sum(local[:,3:]*controls[-1][1][:,3:],axis=1)<0
            local[reverse,3:] *= -1
        controls.append((f,local))
    result = []
    for i in range(1,len(controls)):
        ta,a = controls[max(0,i-2)]
        tb,b = controls[i-1]
        tc,c = controls[i]
        td,d = controls[min(i+1,len(controls)-1)]
        for f in range(tb,tc+int(i==len(controls)-1)):
            u = (f-tb)/(tc-tb)
            local = b + (c-b)*u*u*(3-2*u)
            if ta!=tb: local += (c-a)*u*(1-u)**2*(tc-tb)/(tc-ta)
            if td!=tc: local -= (d-b)*u*u*(1-u)*(tc-tb)/(td-tb)
            world = {}
            for (name,parent),values in zip(parents.items(),local):
                q = Quaternion((values[6],*values[3:6])).normalized()
                m = q.to_matrix().to_4x4()
                m.translation = V(values[:3])
                world[name] = world[parent] @ m if parent else m
            hips = world['Hips'].copy()
            hips.translation /= scale
            for side,s in SIDES:
                sole = stance_shoe(side,stance)
                thigh,shin = leg(hips,sole,s,True)
                for suffix,m in zip(('UpperLeg','LowerLeg','Foot'),(thigh,shin,sole)):
                    m.translation *= scale
                    world[side+suffix] = m
                world[side+'Toes'] = sole @ transform((0,-.053*scale,-.128*scale))
            result.append(world)
    return result


class Body:
    """Segmented shells with material seams and a flexing waist."""
    def __init__(self, small):
        self.small = small
        self.bones, self.parents = rig(READY, small)
        self.scale = .932 if small else 1
        self.parts = defaultdict(lambda: ([],[],[],[],[]))
        self.palette = {
            'Shell': ('#cbd9eb' if small else '#f8ede0', .39, .085),
            'Joint': ('#20283b', .48, .12),
            'Glass': ('#101a30', .19, .42),
            'Kit': ('#1554eb' if small else '#ee3b19', .66, 0),
            'Trim': ('#21f2ee' if small else '#ff9838', .48, .01),
            'Lining': ('#0a2054' if small else '#302b38', .69, 0),
            'Chalk': ('#fbfafa', .62, 0)
        }

    def append(self, bone, mat, points, normals, triangles, blend=None):
        positions, ns, joints, weights, indices = self.parts[mat]
        offset = len(positions)
        matrix = self.bones[bone]
        rot = matrix.to_3x3()
        unit = 1 if bone == 'RacketSocket' else self.scale
        primary = list(self.bones).index(bone)
        for point, n in zip(points, normals):
            positions.append(tuple(matrix @ (V(point)*unit)))
            ns.append(tuple((rot @ V(n)).normalized()))
            other, alpha = blend(point) if blend else (None, 0)
            secondary = list(self.bones).index(other) if alpha else 0
            if alpha == 1:
                joints.append((secondary,0,0,0))
                weights.append((1,0,0,0))
            else:
                joints.append((primary,secondary,0,0))
                weights.append((1-alpha,alpha,0,0))
        indices.extend(offset+i for i in triangles)

    def loft(self, bone, mat, rows, segments=20, at=None, contour=None, blend=None):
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
                        (normals[idx] for idx in remap), (remap[idx] for idx in tris), blend)

    def oval(self,bone,mat,xyz,radii,segments=16,angles=(0,0,0)):
        x,y,z = radii
        rows = [(y*sin(a),x*cos(a),z*cos(a)) for a in np.linspace(-1.53,1.53,9)]
        self.loft(bone,mat,rows,segments,transform(xyz,*angles))

    def torso(self):
        b = self.small
        w = .89 if b else 1
        self.loft('Hips','Lining', [(-.111,.092,.064),(-.07,.163,.098,.012),(-.015,.177,.11,.01),(.057,.154*w,.103*w),(.091,.125*w,.081*w)])
        self.loft('Hips','Joint',[(.002,.158*w,.105*w),(.031,.16*w,.111*w),(.049,.157*w,.107*w),(.053,.15*w,.102*w)])
        # Bias-cut slash across the jersey, mirrored between the two kits.
        def cut(i,a,p):
            if 4 <= i <= 7:
                p.y += (.056 if b else -.056)*sin(a)

        def dye(i,j):
            if i >= 11:
                return 'Trim' if b else 'Chalk'
            if i in (0,1,10):
                return 'Lining'
            if i == 4:
                return 'Trim'
            if i == 6:
                return 'Trim' if b else 'Chalk'
            if j in (6,7,20,21) and i <= 3:
                return 'Lining'
            return 'Kit'

        def flex(p):
            return 'Spine', min(1, max(0, .42-p.y*4.7))

        rows = [(-.195,.157,.111),(-.183,.163,.114),(-.163,.158,.112),
                (-.087,.141,.107),(-.044,.15,.113),(-.032,.151,.114),
                (-.018,.155,.114),(.028,.17,.12),(.128,.191,.126),(.191,.191,.111),
                (.237,.159,.091),(.255,.103,.085),(.271,.084,.078),(.274,.064,.062)]
        self.loft('Chest',dye,[(y,w*x,z*w) for y,x,z in rows],28,contour=cut,blend=flex)
        self.loft('Neck', 'Joint', [(-.063,.067,.065),(.02,.057,.052),(.106,.06,.056)])
        # One and two short bars above the back panel, readable in chase view.
        for k in ([-1,1] if b else [0]):
            self.oval('Chest','Chalk',(.021*k,.144,.119*w),(.013,.058,.011),12,(-8,0,-11))

    def helmet(self):
        b = self.small
        def color(i,j):
            if 4 <= i <= 6 and (j >= 26 or j < 10):
                return 'Glass'
            if i == 7:
                return 'Trim' if b else 'Kit'
            if i == 8:
                return 'Chalk' if b else 'Trim'
            if i > 8 and b:
                return 'Lining'
            return 'Shell'

        def rim(i,a,p):
            if 4 <= i <= 8:
                p.y += .014*(1-cos(a))

        self.loft('Head',color,[
            (-.02,.034,.042,-.052),(-.011,.055,.073,-.03),(.023,.077,.094,-.016),
            (.052,.09,.101,-.008),(.059,.092,.107,-.008),(.073,.095,.111,-.007),
            (.1,.096,.113,-.006),(.122,.096,.112,-.005),(.141,.098,.113,-.004),
            (.149,.098,.111,-.003),(.174,.089,.103),(.194,.066,.081),(.209,.032,.044),
            (.211,.012,.015)],36,contour=rim)
        for side,s in SIDES:
            self.oval('Head','Joint',(s*.09,.093,.013),(.014,.037,.029))
            self.oval('Head','Trim',(s*.10,.093,.013),(.008,.024,.019))
        if b:
            self.oval('Head','Trim',(0,.193,.067),(.049,.042,.046))
            self.oval('Head','Lining',(0,.221,.105),(.069,.066,.073),20)

    def arms(self,side,s):
        b = self.small
        upper,lower,hand = (side+name for name in ('UpperArm','LowerArm','Hand'))
        size = .93 if b else 1
        self.oval(upper,'Joint',(0,0,0),(.077,.077,.077))
        self.loft(upper,'Shell',[(h,r*size,r*size) for h,r in [
            (-.298,.033),(-.271,.044),(-.17,.058),(-.11,.056),(-.05,.066),(.01,.066)]])
        hem = -.063 if b else -.152
        self.loft(upper,lambda i,j: ('Trim','Chalk','Lining','Kit','Kit','Kit','Kit','Kit','Kit')[i],
            [(hem,.067,.067),(hem+.009,.073,.073),(hem+.015,.074,.074),
             (hem+.026,.075,.075),(-.022,.086,.086),(.014,.085,.085),
             (.051,.069,.069),(.072,.051,.051),(.083,.026,.026),(.085,.009,.009)])
        self.oval(lower,'Joint',(0,0,0),(.049,.049,.049))
        self.loft(lower,'Shell',[(h,r*size,r*.92*size) for h,r in [
            (-.255,.027),(-.228,.033),(-.16,.037),(-.098,.049),
            (-.069,.05),(-.036,.046),(-.02,.035)]])
        if s > 0:
            self.loft(lower,lambda i,j: ('Lining','Kit','Chalk','Kit','Lining')[i],[
                (-.251,.033,.033),(-.24,.037,.036),(-.215,.04,.039),
                (-.205,.04,.039),(-.188,.041,.04),(-.185,.04,.039)])
        self.oval(hand,'Joint',(0,0,0),(.035,.034,.035))
        if s > 0:
            self.oval(hand,'Shell',(.009,0,-.044),(.032,.048,.04))
            for i in range(4):
                self.oval(hand,'Shell',(.003,.031-.021*i,-.075),(.032,.012,.016),12)
            self.oval(hand,'Joint',(-.022,.022,-.062),(.014,.031,.016),12,(45,0,-23))
        else:
            self.oval(hand,'Shell',(0,0,-.046),(.023,.043,.055))
            for i in range(4):
                self.oval(hand,'Shell',(.009,.031-.02*i,-.11+.005*abs(i-1)),(.011,.011,.04),12,
                          ((1.5-i)*4,-18-2*i,0))
            self.oval(hand,'Shell',(.024,.021,-.056),(.013,.02,.036),12,(18,-25,0))

    def legs(self,side,s):
        b = self.small
        upper,lower,foot,toe = (side+name for name in ('UpperLeg','LowerLeg','Foot','Toes'))
        size = .95 if b else 1
        self.loft(upper,'Shell',[(h,r*size,r*1.12*size) for h,r in [
            (-.424,.042),(-.395,.06),(-.348,.068),(-.23,.084),
            (-.135,.092),(-.065,.085),(-.041,.065)]])
        hem = -.182 if b else -.255

        def shorts(i,j):
            if i in (0,2):
                return 'Kit'
            if i == 1:
                return 'Trim'
            if j in ((4,5) if s > 0 else (14,15)) and i <= 4:
                return 'Kit' if b else 'Chalk'
            return 'Lining'

        self.loft(upper,shorts,[
            (hem,.089,.102),(hem+.008,.099,.111),(hem+.018,.099,.111),
            (hem+.027,.1,.112),(-.102,.105,.122),(-.026,.103,.116),
            (.032,.096,.105),(.067,.076,.09),(.094,.041,.051)])
        self.oval(lower,'Joint',(0,0,0),(.061,.061,.061))
        self.oval(lower,'Lining',(0,-.004,-.037),(.054,.058,.032))
        self.loft(lower,'Shell',[(h,r*size,r*1.12*size,z) for h,r,z in [
            (-.442,.032,0),(-.395,.036,.003),(-.325,.038,.005),
            (-.215,.052,.011),(-.157,.062,.017),(-.088,.061,.012),
            (-.047,.052,0),(-.026,.044,0)]])
        top = -.139 if b else -.243
        self.loft(lower,lambda i,j: ('Chalk','Chalk','Lining','Kit','Chalk','Trim')[i],[
            (-.462,.04,.045),(-.328,.042,.049,.005),(top-.045,.064 if b else .052,.073 if b else .056,.011),
            (top-.033,.064 if b else .054,.073 if b else .06,.011),(top-.022,.065 if b else .055,.074 if b else .061,.011),
            (top-.013,.066 if b else .056,.075 if b else .062,.011),(top,.066 if b else .056,.075 if b else .062,.011)])
        self.oval(foot,'Joint',(0,.003,0),(.044,.043,.048))
        # Continuous outsole, reinforced heel, toe bumper, lacing bands.
        self.loft(foot,lambda i,j: ('Lining','Lining','Chalk','Chalk','Trim','Lining','Kit','Kit','Kit','Lining','Lining')[i],[
            (-.088,.05,.131,-.06),(-.084,.059,.142,-.06),(-.078,.062,.144,-.06),
            (-.068,.063,.144,-.06),(-.055,.063,.145,-.06),(-.049,.062,.144,-.06),
            (-.042,.061,.142,-.06),(-.029,.06,.137,-.06),(-.016,.055,.106,-.034),
            (.016,.052,.072,.001),(.028,.052,.062,.002),(.031,.039,.046,.002)],24)
        self.oval(toe,'Chalk',(0,.008,-.03),(.053,.017,.05),20,(10,0,0))
        for k in range(3):
            self.oval(foot,'Chalk',(0,.011-.009*k,-.076-.018*k),(.036,.005,.007),12,(8,-8*s,0))

    def build(self):
        self.torso()
        self.helmet()
        for side,s in SIDES:
            self.arms(side,s)
            self.legs(side,s)
        self.palette.update(gear.materials)
        if self.small:
            self.palette['Flame'] = self.palette['Trim']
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
    for clip,poses in animations_for_player(body.small,parents):
        samples = []
        racket = []
        for pose in poses:
            if clip in STROKES:
                racket.append([pose['RacketSocket'] @ V((0,y,0)) for y in (.462,.595)])
            samples.append(list(local_poses(pose,parents)))
        if racket:
            # At 60 Hz the central differences at the string bed and tip
            # must both peak on the same sample as the gameplay event.
            hit = STROKES[clip][0]
            speed = np.linalg.norm(np.gradient(np.array(racket), 1/FPS, axis=0), axis=2)
            peaks = speed.argmax(axis=0)
            assert np.all(peaks == hit), (name, clip, 'contact / peak frames', hit, peaks)
            print(name, clip, 'contact', racket[hit][0], 'centre / tip m/s', speed[hit])
        times = put(np.arange(len(samples))/FPS,'SCALAR',bounds=True)
        channels,samplers = [],[]
        for j in range(len(names)):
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
