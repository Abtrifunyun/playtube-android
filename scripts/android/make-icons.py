import glob, math, os, re, sys

source, target = sys.argv[1], sys.argv[2]


def number(value):
    text = ("%.3f" % value).rstrip("0").rstrip(".")
    return text if text not in ("-0", "") else "0"


def shape_paths(svg):
    out = []
    for tag in re.findall(r"<(path|circle|rect|polygon|ellipse)\b([^>]*)>", svg):
        kind, text = tag
        attrs = dict(re.findall(r'([\w-]+)="([^"]*)"', text))
        if attrs.get("fill") == "none" or "transform" in attrs:
            continue
        if kind == "path":
            out.append(attrs.get("d", ""))
        elif kind == "circle":
            cx, cy, r = (float(attrs.get(k, 0)) for k in ("cx", "cy", "r"))
            out.append("M%s %sa%s %s 0 1 0 %s 0a%s %s 0 1 0 %s 0z" % (
                number(cx - r), number(cy), number(r), number(r), number(2 * r), number(r), number(r), number(-2 * r)))
        elif kind == "rect":
            x, y, w, h = (float(attrs.get(k, 0)) for k in ("x", "y", "width", "height"))
            if w >= 24 and h >= 24:
                continue
            out.append("M%s %sh%sv%sh%sz" % (number(x), number(y), number(w), number(h), number(-w)))
        elif kind == "polygon":
            points = [float(v) for v in re.split(r"[ ,]+", attrs.get("points", "").strip()) if v]
            pairs = ["%s %s" % (number(points[i]), number(points[i + 1])) for i in range(0, len(points) - 1, 2)]
            if pairs:
                out.append("M" + "L".join(pairs) + "z")
    return [d for d in out if d and not re.fullmatch(r"M0[ ,]?0h24v24H0V?0?z?", d)]


with open(target, "w", newline="\n") as f:
    for path in sorted(glob.glob(os.path.join(source, "*.svg"))):
        name = os.path.splitext(os.path.basename(path))[0]
        with open(path, encoding="utf-8") as g:
            paths = shape_paths(g.read())
        if paths:
            f.write('{"%s", "%s"},\n' % (name, " ".join(paths)))
        else:
            print("no shape:", name)
