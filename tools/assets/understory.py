"""Rebuild the six static ground-layer models with Python 3, NumPy and Pillow."""
from math import cos, pi, sin

import numpy as np

from vegetation import Plant, folder, radial, save, spiral, unit, up


def hazel(plant):
    rand = plant.uniform
    for i in range(6):
        angle = spiral * i + rand(-.22, .22)
        reach = rand(.31, .52) if i else .09
        fork = radial(angle) * reach * .48 + up * rand(.11, .29)
        joint = fork + radial(angle + .45) * reach * .34 + up * rand(.24, .38)
        tip = joint + radial(angle - .37) * reach * .28 + up * rand(.26, .55)
        plant.limb([radial(angle) * .045 - up * .08, fork, joint, tip], [.022, .014, .009, .003])
        laterals = []
        for sign in (-1, 1):
            start = fork + (joint - fork) * rand(.04, .73)
            branch = radial(angle + sign * rand(.67, 1.31)) * rand(.21, .34)
            end = start + branch + up * rand(.16, .37)
            plant.stem(start, end, .009, .003)
            laterals.append((start, end))

        # Broad heart-shaped blades with a raised midrib and a fine pointed apex.
        for p, q in [(fork, joint), (joint, tip), *laterals]:
            phase = rand(0, 2 * pi)
            for k in range(7):
                base = p + (q - p) * (k + rand(.52, 1)) / 7
                ray = radial(phase + spiral * k + rand(-.27, .27))
                length = rand(.106, .192)
                span = length * rand(.32, .46)
                axis = length * (ray + rand(-.58, .73) * up)
                wing = span * (np.cross(ray, up) + rand(-.63, .63) * up)
                c = np.array([rand(.057, .103), .18, .027]) * rand(.69, 1.28)
                outline = [(0, 0), (.095, .58), (.31, .98), (.55, .93), (.79, .51),
                           (1, 0), (.76, -.53), (.53, -.91), (.32, -.96), (.08, -.51)]
                points = [base + t * axis + w * wing + t * (1 - t) * span * up
                          for t, w in outline]
                rib = base + .46 * axis + .43 * span * up
                plant.surface([*points, rib],
                              [c * (.58 + .66 * t + .06 * abs(w)) for t, w in outline] + [c * 1.08],
                              [(10, j, (j + 1) % 10) for j in range(10)], blade=True,
                              uv=[(.5 + .5 * w, 1 - t) for t, w in outline] + [(.5, .54)])
        if i % 2:
            continue
        for sign in (-1, 1):
            husk = radial(angle + sign * .97) * .032 - up * .045
            plant.bud(joint, husk, .021, np.array([.37, .143, .032]))


def fern(plant):
    rand = plant.uniform
    green = np.array([.069, .203, .034])
    for i in range(10):
        direction = radial(i * spiral + rand(-.19, .19))
        side = np.cross(direction, up)
        reach = rand(.19, .34) if i < 3 else rand(.39, .61)
        rise = rand(.69, .8) - .48 * reach
        bend = rand(-.14, .14)
        tint = green * rand(.69, 1.26)
        spine = [-.055 * up]
        for j in range(5):
            t = (j + 1) / 5
            q = (direction * reach * t ** 1.6 + side * bend * t * t
                 + up * (rise * sin(t * (1.46 + reach * 1.97)) - .055))
            p = spine[-1]
            spine.append(q)
            tangent = unit(q - p)
            # The pinnae curve along the rachis, progressively shortening towards the tip.
            for k in range(3):
                f = (k + .43) / 3
                u = (j + f) / 5
                if u < .13:
                    continue
                length = .118 * sin(.26 + u * 2.84)
                for sign in (-1, 1):
                    base = p + (f + sign * .047) * (q - p)
                    delta = side * sign * length + tangent * (.033 + .24 * length)
                    normal = unit(np.cross(delta, tangent))
                    wing = unit(np.cross(normal, delta)) * (.009 + .092 * length)
                    bend_leaf = normal * sign * rand(.002, .007)
                    plant.blade(base, delta, wing, bend_leaf, tint * rand(.79, 1.17))
        plant.limb(spine, [.008 - .0013 * j for j in range(6)], tint)
        plant.leaf(q, tangent * .064, .011, tint * 1.19)

    for i in range(2):
        # Two younger fronds with unfurling tips.
        axis = radial(i * spiral + .68)
        center = axis * .094 + up * (.47 + .1 * i)
        p = center - axis * .047
        plant.stem(-up * .04, p, .007, .005, green)
        curl = [p]
        for j in range(1, 10):
            a = j * .79
            q = center + (up * sin(a) - axis * cos(a)) * (.047 - .0034 * j)
            curl.append(q)
        plant.limb(curl, [.005] * len(curl), green * 1.38)


def juniper(plant):
    rand = plant.uniform
    for i in range(6):
        angle = spiral * i + rand(-.22, .22)
        knee = radial(angle) * .048 + up * rand(.029, .096)
        elbow = knee + radial(angle - .27) * rand(.13, .27) + up * rand(.035, .13)
        tip = elbow + radial(angle + .37) * rand(.12, .24) + up * rand(-.031, .087)
        plant.limb([-.07 * up, knee, elbow, tip], [.019, .013, .008, .004])
        for j in range(6):
            p, q = (knee, elbow) if j < 3 else (elbow, tip)
            root = p + (q - p) * ((j % 3) + rand(.13, .94)) / 3
            heading = angle + (-1) ** j * rand(.45, 1.31) + (1.75 if j == 0 else 0)
            spray = radial(heading) * rand(.092, .21) + up * rand(.062, .176)
            green = np.array([.035, .115, .077]) * rand(.72, 1.36)
            plant.stem(root, root + spray, .009, .003, green)
            for k in range(15):
                t = (k + 1) / 16
                base = root + spray * t
                ray = radial(heading + rand(.32, 1.13) * (-1) ** k)
                delta = ray * rand(.054, .101) + up * rand(.018, .079) + spray * .14
                wing = .015 * np.cross(ray, up) + up * rand(-.014, .014)
                tint = green * rand(.8, 1.32) * (.66 + .62 * t)
                plant.surface([base - wing, base + wing, base + delta],
                              [tint * .54, tint, tint * 1.43], [(0, 1, 2)], blade=True,
                              uv=[(0, 1), (1, 1), (.5, 0)])
            if j in (1, 4):
                plant.bud(root + .58 * spray, .035 * up, .018, np.array([.075, .091, .176]))


def sage(plant):
    rand = plant.uniform
    for i in range(6):
        angle = i * spiral + rand(-.2, .2)
        fork = radial(angle) * rand(.048, .177) + up * rand(.021, .093)
        plant.stem(-up * .07, fork, .014, .009)
        for j in (-1, 0, 1):
            heading = angle + j * rand(.79, 2.05)
            knee = fork + radial(heading) * rand(.058, .151) + up * rand(.07, .21)
            tip = knee + radial(heading + .48) * rand(.028, .08) + up * rand(.104, .206)
            plant.limb([fork, knee, tip], [.009, .005, .002])
            for k in range(5):
                p, q = (fork, knee) if k < 2 else (knee, tip)
                base = p + (q - p) * ((k + .38) / 2 if k < 2 else (k - 1.23) / 3)
                silver = np.array([.208, .249, .165]) * (.65 + .143 * k)
                for lobe in (-1, 0, 1):
                    direction = radial(heading + spiral * k + .57 * lobe)
                    delta = direction * rand(.06, .124) + up * rand(.019, .103)
                    plant.leaf(base, delta, rand(.012, .021), silver * rand(.83, 1.19))
            if j == 0:
                stalk = radial(heading) * .027 + up * rand(.09, .17)
                straw = np.array([.48, .33, .13])
                plant.stem(tip, tip + stalk, .003, .001, straw)
                for k in range(4):
                    bud = radial(k * spiral) * .019 + up * .024
                    plant.bud(tip + stalk * (.25 + k * .246), bud, .009, straw * rand(.78, 1.25))


def reed(plant):
    rand = plant.uniform
    wind = radial(.37)
    for i in range(9):
        angle = i * spiral
        root = radial(angle) * rand(.043, .27) - up * .097
        stalk = radial(angle) * rand(.046, .26) + up * rand(.89, 1.41)
        joint = root + .52 * stalk
        tip = root + stalk + wind * rand(.03, .133)
        green = np.array([.128, .186, .048]) * rand(.73, 1.22)
        plant.limb([root, joint, tip], [.011, .008, .004], green)
        for j in range(5):
            direction = radial(angle + j * 3.1 + rand(-.45, .45))
            width = np.cross(direction, up) * rand(.013, .027)
            base = (root + (joint - root) * (.26 + .32 * j) if j < 3
                    else joint + (tip - joint) * (.19 + .34 * (j - 3)))
            reach = direction * rand(.2, .45)
            rise = up * rand(.15, .28)
            bend = rand(1.78, 3.44) if j else rand(2.81, 3.72)
            points, colors = [base], [green * .58]
            for k in range(1, 6):
                t = k / 5
                p = base + reach * t ** 1.38 + rise * sin(t * bend) + wind * .06 * t * t
                wing = width * (1.1 - .73 * t * t)
                tint = green * (.77 + .58 * t)
                points.extend([p - wing, p + wing] if k < 5 else [p])
                colors.extend([tint, tint * .86] if k < 5 else [tint])
            plant.surface(points, colors,
                          [(0, 2, 1), (1, 2, 3), (2, 4, 3), (3, 4, 5),
                           (4, 6, 5), (5, 6, 7), (6, 8, 7), (7, 8, 9)], blade=True,
                          uv=[(.5, 1), (0, .8), (1, .8), (0, .6), (1, .6), (0, .4),
                              (1, .4), (0, .2), (1, .2), (.5, 0)])
        if i < 7:
            straw = np.array([.415, .253, .12]) * rand(.7, 1.26)
            plume = up * rand(.159, .243) + wind * rand(.049, .16)
            plant.stem(tip, tip + plume, .005, .002, straw)
            for j in range(24):
                t = j / 24
                delta = plume * .32 + radial(j * spiral) * rand(.033, .084) * (1 - .82 * t)
                plant.leaf(tip + t * plume, delta, rand(.006, .014),
                           straw * (.77 + .83 * t), textured=False)


def broom(plant):
    rand = plant.uniform
    for i in range(7):
        angle = spiral * i + rand(-.25, .25)
        fork = radial(angle) * rand(.091, .237) + up * rand(.045, .24)
        plant.stem(-.07 * up, fork, .012, .008)
        for j in (-1, 1):
            heading = angle + j * rand(.39, 1.33)
            knee = fork + radial(heading) * rand(.058, .195) + up * rand(.19, .35)
            tip = knee + radial(heading - .49) * rand(.052, .118) + up * rand(.25, .57)
            green = np.array([.107, .161, .029]) * rand(.71, 1.24)
            plant.limb([fork, knee, tip], [.008, .005, .002], green)
            for k in range(4):
                p, q = (fork, knee) if k < 2 else (knee, tip)
                base = p + (q - p) * (.21 + (k % 2) * .51)
                for lobe in (-1, 0, 1):
                    ray = radial(heading + k * spiral + lobe * .72)
                    delta = ray * rand(.038, .103) + up * rand(.024, .104)
                    plant.leaf(base, delta, rand(.012, .019), green * rand(.8, 1.5))
            for k in range(3):
                base = knee + (tip - knee) * (.28 + .33 * k)
                direction = radial(heading + k * spiral)
                length = rand(.032, .055)
                center = base + length * direction
                wing = .54 * length * np.cross(direction, up)
                gold = np.array([.79, rand(.36, .58), .014])
                # Lower keel and wings, with the broad banner opening above them.
                for axis, spread, fold in [(direction - .28 * up, .91, -.31 * up),
                                           (.42 * direction + 1.2 * up, 1., -.32 * direction)]:
                    outline = [(0, 0), (.34, -.67), (.72, -1.), (.94, -.64), (1, -.22),
                               (.92, 0), (1, .33), (.9, .76), (.66, 1.), (.3, .55)]
                    points = [base + length * (t * axis + w * w * fold) + w * spread * wing
                              for t, w in outline]
                    plant.surface([*points, base + .57 * length * axis],
                                  [gold * (.59 + .61 * t) for t, _ in outline] + [gold],
                                  [(10, m, (m + 1) % 10) for m in range(10)], blade=True, petal=True,
                                  uv=[(.5 + .5 * w, 1 - t) for t, w in outline] + [(.5, .43)])
                plant.bud(base, center - base, length * .24, gold * .87)


if __name__ == "__main__":
    output = folder / "understory"
    output.mkdir(exist_ok=True)
    for grow in (hazel, fern, juniper, sage, reed, broom):
        plant = Plant(grow.__name__)
        grow(plant)
        save(output / f"{plant.name}.glb", plant)
