#!/usr/bin/env python3
"""Generates hl2u_testmap.vmf plus the comparison camera files.

One source of truth for geometry, bays and cameras:
    python gen_testmap.py            -> writes, next to this script:
        hl2u_testmap.vmf
        camera_positions.txt
        pc_tour.cfg
        wiiu_cmdscript.txt

Only stock Half-Life 2 materials and models are referenced, so the compiled
map runs on an unmodified HL2 install. See README.md for the layout.
"""
import math
import os

HERE = os.path.dirname(os.path.abspath(__file__))

NODRAW = "tools/toolsnodraw"
SKY = "tools/toolsskybox"
TRIGGER = "tools/toolstrigger"
LADDER = "tools/toolsinvisibleladder"

WALL = "concrete/concretewall008a"     # LMG + $detail
FLOOR = "concrete/concretefloor001a"   # LMG + $detail + $bumpmap
TRIM = "tile/tilefloor001a"            # plain LMG

# World layout --------------------------------------------------------------
X0, X1 = -2048, 2048          # playable interior
Y0, Y1 = -1280, 1280
ZFLOOR = 0                    # ground level
ZPIT = -256                   # bottom of the water pits / top of shell floor
ZTOP = 1024                   # sky ceiling
BAYW = 512
HALL = 256                    # hall is y -256..256
WALLH = 384                   # bay partition / back wall height
TILE = 256


class Vmf:
    def __init__(self):
        self.nid = 0
        self.world = []
        self.ents = []

    def id(self):
        self.nid += 1
        return self.nid

    # -- brushes -----------------------------------------------------------
    def box(self, mins, maxs, mats, disp=None, lmscale=16, scale=0.25, fit=None):
        """Axis-aligned brush. mats: str or dict(top,bottom,west,east,north,south,'*').
        disp: dict for a displacement on the top face. fit: dict face -> texture size in
        texels; that face gets exactly one copy of the texture (for render-target screens).
        Returns (text, side ids)."""
        x0, y0, z0 = mins
        x1, y1, z1 = maxs
        assert x0 < x1 and y0 < y1 and z0 < z1, (mins, maxs)
        if isinstance(mats, str):
            mats = {"*": mats}
        faces = [
            ("top", ((x0, y1, z1), (x1, y1, z1), (x1, y0, z1)), "[1 0 0 0]", "[0 -1 0 0]"),
            ("bottom", ((x0, y0, z0), (x1, y0, z0), (x1, y1, z0)), "[1 0 0 0]", "[0 -1 0 0]"),
            ("west", ((x0, y1, z1), (x0, y0, z1), (x0, y0, z0)), "[0 1 0 0]", "[0 0 -1 0]"),
            ("east", ((x1, y1, z0), (x1, y0, z0), (x1, y0, z1)), "[0 1 0 0]", "[0 0 -1 0]"),
            ("north", ((x1, y1, z1), (x0, y1, z1), (x0, y1, z0)), "[1 0 0 0]", "[0 0 -1 0]"),
            ("south", ((x1, y0, z0), (x0, y0, z0), (x0, y0, z1)), "[1 0 0 0]", "[0 0 -1 0]"),
        ]
        sid = {}
        out = ["\tsolid\n\t{\n\t\t\"id\" \"%d\"\n" % self.id()]
        for name, pts, ua, va in faces:
            m = mats.get(name, mats.get("*", NODRAW))
            i = self.id()
            sid[name] = i
            plane = " ".join("(%g %g %g)" % p for p in pts)
            out.append("\t\tside\n\t\t{\n")
            out.append("\t\t\t\"id\" \"%d\"\n\t\t\t\"plane\" \"%s\"\n" % (i, plane))
            out.append("\t\t\t\"material\" \"%s\"\n" % m.upper())
            us = vs = scale
            if fit and name in fit:
                ua, va, us, vs = self._fit(name, mins, maxs, fit[name])
            out.append("\t\t\t\"uaxis\" \"%s %g\"\n\t\t\t\"vaxis\" \"%s %g\"\n" % (ua, us, va, vs))
            out.append("\t\t\t\"rotation\" \"0\"\n\t\t\t\"lightmapscale\" \"%d\"\n" % lmscale)
            out.append("\t\t\t\"smoothing_groups\" \"0\"\n")
            if disp is not None and name == "top":
                out.append(self._dispinfo((x0, y0, z1), disp))
            out.append("\t\t}\n")
        out.append("\t}\n")
        return "".join(out), sid

    @staticmethod
    def _fit(name, mins, maxs, tex):
        """Axes for a vertical x/y face so the texture covers it once, upright and not
        mirrored as seen from outside. Hammer: u = dot(p, uaxis) / us + ushift."""
        (x0, y0, z0), (x1, y1, z1) = mins, maxs
        if name in ("south", "north"):
            a0, a1, sgn, axis = x0, x1, (1 if name == "south" else -1), "%d 0 0"
        else:
            a0, a1, sgn, axis = y0, y1, (1 if name == "east" else -1), "0 %d 0"
        us = (a1 - a0) / float(tex)
        ushift = -(a0 if sgn > 0 else -a1) / us
        vs = (z1 - z0) / float(tex)
        vshift = z1 / vs
        return ("[%s %g]" % (axis % sgn, ushift), "[0 0 -1 %g]" % vshift, us, vs)

    def _dispinfo(self, start, d):
        p = d.get("power", 3)
        n = 2 ** p + 1
        hfun = d.get("height", lambda r, c: 0.0)
        afun = d.get("alpha", lambda r, c: 0.0)
        o = ["\t\t\tdispinfo\n\t\t\t{\n"]
        o.append("\t\t\t\t\"power\" \"%d\"\n\t\t\t\t\"startposition\" \"[%g %g %g]\"\n" % ((p,) + start))
        o.append("\t\t\t\t\"flags\" \"0\"\n\t\t\t\t\"elevation\" \"0\"\n\t\t\t\t\"subdiv\" \"0\"\n")

        def block(name, rowfun, rows=n):
            o.append("\t\t\t\t%s\n\t\t\t\t{\n" % name)
            for r in range(rows):
                o.append("\t\t\t\t\t\"row%d\" \"%s\"\n" % (r, rowfun(r)))
            o.append("\t\t\t\t}\n")

        block("normals", lambda r: " ".join("0 0 1" for _ in range(n)))
        block("distances", lambda r: " ".join("%.2f" % max(0.0, hfun(r, c)) for c in range(n)))
        block("offsets", lambda r: " ".join("0 0 0" for _ in range(n)))
        block("offset_normals", lambda r: " ".join("0 0 1" for _ in range(n)))
        block("alphas", lambda r: " ".join("%.0f" % min(255, max(0, afun(r, c))) for c in range(n)))
        block("triangle_tags", lambda r: " ".join("9" for _ in range(2 * (n - 1))), rows=n - 1)
        o.append("\t\t\t\tallowed_verts\n\t\t\t\t{\n\t\t\t\t\t\"10\" \"-1 -1 -1 -1 -1 -1 -1 -1 -1 -1\"\n\t\t\t\t}\n")
        o.append("\t\t\t}\n")
        return "".join(o)

    def wbox(self, mins, maxs, mats, **kw):
        txt, sid = self.box(mins, maxs, mats, **kw)
        self.world.append(txt)
        return sid

    # -- entities ----------------------------------------------------------
    def ent(self, classname, origin=None, solids=None, outputs=None, **kv):
        o = ["entity\n{\n\t\"id\" \"%d\"\n\t\"classname\" \"%s\"\n" % (self.id(), classname)]
        if origin is not None:
            o.append("\t\"origin\" \"%g %g %g\"\n" % tuple(origin))
        for k, v in kv.items():
            o.append("\t\"%s\" \"%s\"\n" % (k, v))
        if outputs:
            o.append("\tconnections\n\t{\n")
            for k, v in outputs:
                o.append("\t\t\"%s\" \"%s\"\n" % (k, v))
            o.append("\t}\n")
        for s in solids or []:
            o.append(s)
        o.append("}\n")
        self.ents.append("".join(o))

    def bent(self, classname, boxes, outputs=None, **kv):
        """Brush entity from a list of (mins, maxs, mats) tuples."""
        solids = []
        sids = []
        for b in boxes:
            t, s = self.box(*b[:3], **(b[3] if len(b) > 3 else {}))
            solids.append(t)
            sids.append(s)
        self.ent(classname, solids=solids, outputs=outputs, **kv)
        return sids

    def detail(self, mins, maxs, mats):
        return self.bent("func_detail", [(mins, maxs, mats)])[0]

    def write(self, path, worldkv):
        o = ["versioninfo\n{\n\t\"editorversion\" \"400\"\n\t\"editorbuild\" \"8864\"\n"
             "\t\"mapversion\" \"1\"\n\t\"formatversion\" \"100\"\n\t\"prefab\" \"0\"\n}\n",
             "visgroups\n{\n}\n", "viewsettings\n{\n\t\"bSnapToGrid\" \"1\"\n\t\"bShowGrid\" \"1\"\n"
             "\t\"bShowLogicalGrid\" \"0\"\n\t\"nGridSpacing\" \"64\"\n\t\"bShow3DGrid\" \"0\"\n}\n",
             "world\n{\n\t\"id\" \"%d\"\n\t\"mapversion\" \"1\"\n\t\"classname\" \"worldspawn\"\n" % self.id()]
        for k, v in worldkv.items():
            o.append("\t\"%s\" \"%s\"\n" % (k, v))
        o.extend(self.world)
        o.append("}\n")
        o.extend(self.ents)
        o.append("cameras\n{\n\t\"activecamera\" \"-1\"\n}\ncordon\n{\n\t\"mins\" \"(-1024 -1024 -1024)\"\n"
                 "\t\"maxs\" \"(1024 1024 1024)\"\n\t\"active\" \"0\"\n}\n")
        with open(path, "w", newline="\r\n") as f:
            f.write("".join(o))


V = Vmf()

# ---------------------------------------------------------------------------
# Bays. Index 0..7 west->east; row N (y>0) or S (y<0).
# ---------------------------------------------------------------------------
BAYS = []      # dicts: key,row,i,title,roof,closed,floor
CAMERAS = []   # (key, x, y, z, pitch, yaw, what)


def bay(key, row, i, title, roof=False, closed=False, floor=FLOOR):
    b = dict(key=key, row=row, i=i, title=title, roof=roof, closed=closed, floor=floor)
    b["xl"] = X0 + BAYW * i
    b["xr"] = b["xl"] + BAYW
    b["cx"] = b["xl"] + BAYW // 2
    b["s"] = 1 if row == "N" else -1
    BAYS.append(b)
    return b


B = {}
for args in [
    ("lmg", "N", 0, "N1 LightmappedGeneric: plain / bump / envmap / detail / selfillum", True, False, FLOOR),
    ("lmgalpha", "N", 1, "N2 LMG alphatest + translucent, LightmappedTwoTexture, LightmappedReflective, WindowImposter", False, False, TRIM),
    ("wvt", "N", 2, "N3 WorldVertexTransition displacements, detail props, WorldTwoTextureBlend", False, False, "nature/dirtfloor001a"),
    ("waterexp", "N", 3, "N4 Water (expensive, reflect+refract) + underwater fog", False, False, FLOOR),
    ("watercheap", "N", 4, "N5 Water (cheap, $forcecheap)", False, False, FLOOR),
    ("refract", "N", 5, "N6 Refract: brush, model, sprite and particle refraction", False, False, TRIM),
    ("glass", "N", 6, "N7 ShatteredGlass (func_breakable_surf) + func_breakable glass", False, False, FLOOR),
    ("monitors", "N", 7, "N8 Monitors: UnlitTwoTexture camera screen, MonitorScreen, UnlitGeneric", True, True, TRIM),
    ("props", "S", 0, "S1 VertexLitGeneric props: plain / envmap / selfillum / translucent / phong", False, False, FLOOR),
    ("faces", "S", 1, "S2 Characters: Eyes, Eyeball, EyeRefract, EyeGlint, Teeth, phong skin", False, False, TRIM),
    ("fx", "S", 2, "S3 Sprite, SpriteCard particles, ParticleSphere smokestack", True, True, FLOOR),
    ("decals", "S", 3, "S4 Overlays, decals (DecalModulate, selfillum decal), Cable ropes", False, False, FLOOR),
    ("lights", "S", 4, "S5 Lights: light, light_spot, light_dynamic, styles, texlight", True, True, TRIM),
    ("flash", "S", 5, "S6 Flashlight + env_projectedtexture (dark room)", True, True, FLOOR),
    ("physics", "S", 6, "S7 Physics, breakables, ragdoll, func_door, ladder, func_illusionary", False, False, FLOOR),
    ("unsup", "S", 7, "S8 Stock shaders the port does NOT register (fallback check)", False, False, TRIM),
]:
    B[args[0]] = bay(*args)

PITS = {"waterexp": (512, 1024), "watercheap": (512, 1024)}   # y range of the pit


def bay_of(x, y):
    for b in BAYS:
        if b["xl"] <= x < b["xr"] and ((b["s"] > 0 and y >= HALL) or (b["s"] < 0 and y < -HALL)):
            return b
    return None


def L(b, lx, ly):
    """Bay-local -> world. lx = offset from the bay centre line, ly = distance from the
    hall centre line (|y|). The south row is mirrored in x and y, so negative lx is always
    on the left of the screen for the bay's camera. Bay interiors span ly 256..1264."""
    return b["cx"] + b["s"] * lx, b["s"] * ly


def lbox(b, lx, ly, w, d, z0, z1):
    x, y = L(b, lx, ly)
    return (x - w / 2, y - d / 2, z0), (x + w / 2, y + d / 2, z1)


def front(b):
    """Name of the face that looks toward the hall."""
    return "south" if b["s"] > 0 else "north"


def facing_yaw(b):
    return 270 if b["s"] > 0 else 90


def cam(key, x, y, z, pitch, yaw, what):
    CAMERAS.append((key, x, y, z, pitch, yaw, what))


def bay_cam(b, what, ly=280, z=96, pitch=12, lx=0, yaw=None, key=None):
    x, y = L(b, lx, ly)
    cam(key or b["key"], x, y, z, pitch, yaw if yaw is not None else (90 if b["s"] > 0 else 270), what)


def slab(b, lx, ly, w, h, mat, d=16, z0=0, entity=True, back=None):
    """Display panel: material on every visible face."""
    mins, maxs = lbox(b, lx, ly, w, d, z0, z0 + h)
    mats = {"*": mat, "bottom": NODRAW}
    if back:
        mats["north" if b["s"] > 0 else "south"] = back
    if entity:
        return V.detail(mins, maxs, mats)
    return V.wbox(mins, maxs, mats)


def light(origin, color, kind="light", **kv):
    base = {"_light": color, "_lightHDR": "-1 -1 -1 1", "_lightscaleHDR": "1",
            "_constant_attn": "0", "_linear_attn": "0", "_quadratic_attn": "1",
            "_fifty_percent_distance": "0", "_zero_percent_distance": "0", "style": "0"}
    base.update(kv)
    V.ent(kind, origin, **base)


def cubemap(origin):
    V.ent("env_cubemap", origin, cubemapsize="0", sides="")


# ---------------------------------------------------------------------------
# Shell, ground, walls
# ---------------------------------------------------------------------------
T = 16
V.wbox((X0 - T, Y0 - T, ZPIT - T), (X1 + T, Y1 + T, ZPIT), {"*": SKY, "top": FLOOR})       # floor
V.wbox((X0 - T, Y0 - T, ZTOP), (X1 + T, Y1 + T, ZTOP + T), SKY)                             # sky
V.wbox((X0 - T, Y0 - T, ZPIT), (X0, Y1 + T, ZTOP), SKY)
V.wbox((X1, Y0 - T, ZPIT), (X1 + T, Y1 + T, ZTOP), SKY)
V.wbox((X0, Y0 - T, ZPIT), (X1, Y0, ZTOP), SKY)
V.wbox((X0, Y1, ZPIT), (X1, Y1 + T, ZTOP), SKY)

TILE_TOP = {}   # (tx, ty) -> side id of the tile's top face (for overlays)
for tx in range(X0, X1, TILE):
    for ty in range(Y0, Y1, TILE):
        b = bay_of(tx + 1, ty + 1)
        if b and b["key"] in PITS:
            lo, hi = PITS[b["key"]]
            if lo <= ty < hi:
                continue
        top = b["floor"] if b else FLOOR
        sid = V.wbox((tx, ty, ZPIT), (tx + TILE, ty + TILE, ZFLOOR), {"*": WALL, "top": top})
        TILE_TOP[(tx, ty)] = sid["top"]

# perimeter: bay back walls (high) and hall end walls (low, so the 3D sky shows)
V.wbox((X0, Y1 - T, 0), (X1, Y1, WALLH), WALL)
V.wbox((X0, Y0, 0), (X1, Y0 + T, WALLH), WALL)
for xa, xb in ((X0, X0 + T), (X1 - T, X1)):
    V.wbox((xa, HALL, 0), (xb, Y1 - T, WALLH), WALL)
    V.wbox((xa, Y0 + T, 0), (xb, -HALL, WALLH), WALL)
    V.wbox((xa, -HALL, 0), (xb, HALL, 128), WALL)
# partitions
for k in range(1, 8):
    xb = X0 + BAYW * k
    V.wbox((xb - 8, HALL, 0), (xb + 8, Y1 - T, WALLH), WALL)
    V.wbox((xb - 8, Y0 + T, 0), (xb + 8, -HALL, WALLH), WALL)
# roofs and closed fronts
for b in BAYS:
    ya, yb = sorted((b["s"] * HALL, b["s"] * (Y1 - T)))
    if b["roof"]:
        V.wbox((b["xl"] - 8, ya, WALLH), (b["xr"] + 8, yb, WALLH + 16), {"*": WALL, "bottom": TRIM})
    if b["closed"]:
        fa, fb = sorted((b["s"] * HALL, b["s"] * (HALL + 16)))
        g0, g1 = b["cx"] - 56, b["cx"] + 56
        V.wbox((b["xl"] + 8, fa, 0), (g0, fb, WALLH), WALL)
        V.wbox((g1, fa, 0), (b["xr"] - 8, fb, WALLH), WALL)
        V.wbox((g0, fa, 128), (g1, fb, WALLH), WALL)

# per-bay label trigger + game_text, and a cubemap
for n, b in enumerate(BAYS):
    tname = "txt_" + b["key"]
    V.ent("game_text", (b["cx"], b["s"] * 128, 300), targetname=tname, message=b["title"],
          x="-1", y="0.03", effect="0", color="255 255 255", color2="240 110 0",
          fadein="0.1", fadeout="0.3", holdtime="6", fxtime="0.25", channel="1", spawnflags="1")
    ya, yb = sorted((b["s"] * 8, b["s"] * (Y1 - 24)))
    V.bent("trigger_multiple", [((b["xl"] + 12, ya, -248), (b["xr"] - 12, yb, WALLH - 8), TRIGGER)],
           outputs=[("OnStartTouch", "%s,Display,,0,-1" % tname)],
           spawnflags="1", wait="1", StartDisabled="0")
    cx, cy = L(b, 0, 450)
    cubemap((cx, cy, 96))

# ---------------------------------------------------------------------------
# Global entities: sun, fog, shadows, tonemap, sky camera, player
# ---------------------------------------------------------------------------
V.ent("light_environment", (-1800, 0, 512), angles="-60 75 0", pitch="-60",
      _light="255 245 225 400", _ambient="165 185 215 90",
      _lightHDR="-1 -1 -1 1", _lightscaleHDR="1", _ambientHDR="-1 -1 -1 1", _AmbientScaleHDR="1",
      SunSpreadAngle="0")
V.ent("shadow_control", (-1800, 32, 512), angles="80 75 0", color="96 96 96", distance="100",
      disableallshadows="0")
V.ent("env_fog_controller", (-1800, 64, 512), targetname="fog_main", fogenable="1", fogblend="0",
      fogcolor="190 200 215", fogcolor2="190 200 215", fogdir="1 0 0", use_angles="0",
      fogstart="1200", fogend="7000", fogmaxdensity="0.7", farz="-1", spawnflags="1", angles="0 0 0")
V.ent("env_tonemap_controller", (-1800, 96, 512), targetname="tonemap")
V.ent("info_player_start", (-1950, 0, 8), angles="0 0 0", spawnflags="0")
V.ent("item_suit", (-1950, 0, 8), angles="0 0 0", spawnflags="0")
V.ent("game_text", (-1900, 0, 300), targetname="txt_hall",
      message="HL2U test map - hall: sun, shadows, 2D + 3D sky", x="-1", y="0.03", effect="0",
      color="255 255 255", color2="240 110 0", fadein="0.1", fadeout="0.3", holdtime="6",
      fxtime="0.25", channel="1", spawnflags="1")
V.bent("trigger_multiple", [((X0 + 24, -HALL + 16, 8), (X0 + 360, HALL - 16, 200), TRIGGER)],
       outputs=[("OnStartTouch", "txt_hall,Display,,0,-1")], spawnflags="1", wait="1", StartDisabled="0")

# hall: pillars for sun shadows, a couple of physics props for RTT (Shadow shader) blobs
for px in range(-1792, 1793, 512):
    for py in (-200, 200):
        V.wbox((px - 16, py - 16, 0), (px + 16, py + 16, 256), {"*": WALL, "top": TRIM})
V.ent("prop_physics", (-1500, -60, 0), model="models/props_c17/oildrum001.mdl", angles="0 0 0",
      spawnflags="1", skin="0")
V.ent("prop_physics", (-1450, 60, 20), model="models/props_junk/wood_crate001a.mdl", angles="0 30 0",
      spawnflags="1")
V.ent("prop_dynamic", (-1400, 0, 0), model="models/combine_soldier.mdl", angles="0 180 0",
      solid="6", DefaultAnim="idle_unarmed", DisableBoneFollowers="1")
cubemap((-1700, 0, 96))
cubemap((0, 0, 96))
cubemap((1700, 0, 96))
cam("hall_sun", -1950, 0, 40, 6, 0, "Sun lighting and lightmap shadows of the pillars, RTT shadows of the drum/crate/soldier, fog toward the far end, 2D sky + 3D skybox over the east wall.")
cam("sky", 0, 0, 0, -28, 0, "2D skybox (sky_day01_01) and 3D skybox buildings above the low east wall; distant fog on the 3D sky.")
cam("sky_up", 0, 0, 0, -70, 135, "Sky ceiling (Sky shader, HDR/LDR sky faces) - should be seamless, no edges.")

# 3D skybox: separate sealed room, scale 16. World (0,0,0) <-> camera.
SX0, SX1, SY0, SY1, SZ0, SZ1 = -1024, 1024, -1024, 1024, 1536, 2048
V.wbox((SX0 - T, SY0 - T, SZ0 - T), (SX1 + T, SY1 + T, SZ0), SKY)
V.wbox((SX0 - T, SY0 - T, SZ1), (SX1 + T, SY1 + T, SZ1 + T), SKY)
V.wbox((SX0 - T, SY0 - T, SZ0), (SX0, SY1 + T, SZ1), SKY)
V.wbox((SX1, SY0 - T, SZ0), (SX1 + T, SY1 + T, SZ1), SKY)
V.wbox((SX0, SY0 - T, SZ0), (SX1, SY0, SZ1), SKY)
V.wbox((SX0, SY1, SZ0), (SX1, SY1 + T, SZ1), SKY)
SKYCAM_Z = 1568
V.wbox((SX0, SY0, SZ0), (SX1, SY1, SKYCAM_Z - 2), {"*": NODRAW, "top": "nature/dirtfloor006a"}, lmscale=64)
V.ent("sky_camera", (0, 0, SKYCAM_Z), angles="0 0 0", scale="16", fogenable="1", fogblend="0",
      fogcolor="190 200 215", fogcolor2="190 200 215", fogdir="1 0 0", use_angles="0",
      fogstart="1200", fogend="9000")
bmats = ["brick/brickwall001a", WALL, "building_template/building_template029o", "metal/citadel_metalwall072a"]
k = 0
for ang in range(0, 360, 24):
    r = 330 + 170 * ((k * 7) % 5) / 4.0
    bx = r * math.cos(math.radians(ang))
    by = r * math.sin(math.radians(ang))
    w = 40 + 16 * (k % 3)
    h = 70 + 40 * ((k * 3) % 5)
    bx, by = round(bx / 8) * 8, round(by / 8) * 8
    V.wbox((bx - w / 2, by - w / 2, SKYCAM_Z - 2), (bx + w / 2, by + w / 2, SKYCAM_Z + h),
           {"*": bmats[k % len(bmats)], "bottom": NODRAW}, lmscale=32)
    k += 1

# ---------------------------------------------------------------------------
# N1  LightmappedGeneric
# ---------------------------------------------------------------------------
b = B["lmg"]
back = [("tile/tilefloor001a", "plain"), ("metal/metalstair002a", "$bumpmap"),
        ("metal/citadel_metalwall076a", "$envmap"), ("metal/citadel_metalwall072a", "$bumpmap+$envmap")]
for n, (m, _) in enumerate(back):
    slab(b, -180 + 120 * n, 900, 104, 288, m, z0=0)
frontrow = [("brick/brickwall001a", "$detail"), ("building_template/building_template029o", "$selfillum"),
            ("lights/fluorescentcool001a", "$selfillum texlight"), (FLOOR, "$detail+$bumpmap")]
for n, (m, _) in enumerate(frontrow):
    slab(b, -180 + 120 * n, 640, 104, 96, m, z0=0)
x, y = L(b, 0, 300)
light((x, y, 300), "255 235 210 250")
x, y = L(b, 0, 760)
light((x, y, 340), "220 230 255 180")
bay_cam(b, "Back row L->R: plain LMG (tilefloor001a), $bumpmap (metalstair002a), $envmap only (citadel_metalwall076a), $bumpmap+$envmap (citadel_metalwall072a). Front row: $detail brick, $selfillum windows, fluorescent texlight, $detail+$bumpmap floor. Envmaps need buildcubemaps.")

# ---------------------------------------------------------------------------
# N2  alphatest / translucent / two-texture / reflective / window imposter
# ---------------------------------------------------------------------------
b = B["lmgalpha"]
slab(b, 0, 1150, 480, 300, "brick/brickwall001a", d=16)          # backdrop behind the panes
panes = [("metal/metalfence007a", "alphatest"), ("glass/glasswindow001b", "translucent"),
         ("glass/combineglass001a", "translucent+envmapmask"), ("glass/glasswindow018a_cracked", "LightmappedTwoTexture")]
for n, (m, _) in enumerate(panes):
    slab(b, -180 + 120 * n, 820, 104, 224, m, d=4, z0=16)
    slab(b, -180 + 120 * n, 820, 112, 16, TRIM, d=16, z0=0)
slab(b, -120, 1000, 160, 192, "dev/dev_windowportal", d=8, z0=32)  # WindowImposter
# LightmappedReflective lies flat (it reflects through the water reflection path)
mins, maxs = lbox(b, 120, 1000, 192, 192, 0, 24)
V.detail(mins, maxs, {"*": TRIM, "top": "glass/reflectiveglass001"})
V.ent("prop_physics", L(b, 120, 1000) + (24 + 20,), model="models/props_junk/wood_crate001a.mdl",
      angles="0 20 0", spawnflags="1")
bay_cam(b, "Panes L->R: alphatest fence, plain translucent glass, combine glass (translucent + envmap mask), cracked glass (LightmappedTwoTexture). Behind left: WindowImposter (dev_windowportal). Right: flat LightmappedReflective glass reflecting a crate.")

# ---------------------------------------------------------------------------
# N3  WorldVertexTransition displacements
# ---------------------------------------------------------------------------
b = B["wvt"]


def hill(amp):
    return lambda r, c: amp * math.sin(math.pi * r / 8) * math.sin(math.pi * c / 8)


def blend_diag(r, c):
    return 255.0 * (r + c) / 16.0


def blend_blob(r, c):
    d = math.hypot(r - 4, c - 4)
    return 255.0 * max(0.0, 1.0 - d / 4.5)


disps = [("nature/blenddirtgrass008a", -120, 660, blend_diag, 24, "WVT + $detail (macro), redgrass detail props"),
         ("concrete/blendconcretegravel001a", 120, 660, blend_blob, 8, "WVT + $bumpmap + envmap"),
         ("nature/blendcliffgrass001a", -120, 900, blend_blob, 40, "plain WVT"),
         ("nature/dirtfloor001a", 120, 900, lambda r, c: 0, 16, "LMG displacement")]
for m, lx, ly, af, amp, _ in disps:
    mins, maxs = lbox(b, lx, ly, 224, 224, 0, 8)
    V.wbox(mins, maxs, {"*": NODRAW, "top": m}, disp=dict(power=3, height=hill(amp), alpha=af))
slab(b, 0, 1130, 448, 160, "shadertest/worldtwotextureblend", d=16)   # WorldTwoTextureBlend
bay_cam(b, "Front L: blenddirtgrass008a (WVT + $detail, red grass detail sprites/models), front R: blendconcretegravel001a (WVT bump+envmap). Back L: blendcliffgrass001a (plain WVT hill), back R: dirtfloor001a LMG displacement. Back wall: shadertest/worldtwotextureblend (WorldTwoTextureBlend).", z=128, pitch=20)

# ---------------------------------------------------------------------------
# N4 / N5  Water
# ---------------------------------------------------------------------------
for key, mat in (("waterexp", "nature/water_canals_water2"), ("watercheap", "nature/water_canals_cheap001")):
    b = B[key]
    lo, hi = PITS[key]
    V.wbox((b["xl"], lo, ZPIT), (b["xr"], hi, -32), {"*": NODRAW, "top": mat})
    # underwater contents
    V.ent("prop_physics", (b["cx"] - 60, 900, ZPIT + 12), model="models/props_junk/cinderblock01a.mdl",
          angles="0 30 0", spawnflags="1")
    V.wbox((b["cx"] + 40, 860, ZPIT), (b["cx"] + 120, 940, ZPIT + 160), {"*": "brick/brickwall001a"})
    V.ent("prop_physics", (b["cx"] - 120, 640, -32), model="models/props_junk/wood_crate001a.mdl",
          angles="0 15 0", spawnflags="0")
    V.ent("prop_physics", (b["cx"] + 100, 700, -26), model="models/props_c17/oildrum001.mdl",
          angles="90 0 0", spawnflags="0")
    light((b["cx"], 760, -150), "200 230 255 120")
    slab(b, 0, 1150, 400, 256, "brick/brickwall001a", d=16)   # something to reflect
bay_cam(B["waterexp"], "Expensive water (water_canals_water2, $forceexpensive): real-time reflection of the brick wall/sky, refraction of the pit, animated normal map, fog toward the bottom. Floating crate + drum.", z=48, pitch=18)
bay_cam(B["waterexp"], "Underwater: water fog volume (52 49 44, 300 units), bottom material from below, refracted surface overhead, sunk cinderblock and brick pillar.", ly=586, z=-210, pitch=-5, key="waterexp_under")
bay_cam(B["watercheap"], "Cheap water (water_canals_cheap001, $forcecheap): envmap reflection only (needs buildcubemaps), no real-time reflection; compare against N4 at the same angle.", z=48, pitch=18)

# ---------------------------------------------------------------------------
# N6  Refract
# ---------------------------------------------------------------------------
b = B["refract"]
slab(b, 0, 1150, 480, 300, "brick/brickwall001a", d=16)
slab(b, -150, 860, 128, 192, "shadertest/glassbrick", d=16, z0=0)       # world Refract
x, y = L(b, -20, 860)
V.ent("prop_dynamic", (x, y, 54), model="models/props_c17/door02_double.mdl", angles="0 0 0", solid="6")
x, y = L(b, 110, 860)
V.ent("prop_dynamic", (x, y, 30), model="models/props_combine/combine_barricade_short01a.mdl",
      angles="0 90 0", solid="6")
x, y = L(b, 180, 1020)
V.ent("prop_dynamic", (x, y, 0), model="models/props_lab/generatortube.mdl", angles="0 0 0", solid="6")
x, y = L(b, -170, 1040)
V.ent("prop_dynamic", (x, y, 60), model="models/props_lab/crystalholder_crystal.mdl", angles="0 0 0", solid="6")
x, y = L(b, 60, 760)
V.ent("env_sprite", (x, y, 150), model="sprites/heatwave.vmt", rendermode="0", renderamt="255",
      rendercolor="255 255 255", scale="0.5", spawnflags="1", framerate="10", GlowProxySize="2")
x, y = L(b, 60, 980)
V.ent("info_particle_system", (x, y, 8), effect_name="fire_medium_heatwave", start_active="1",
      targetname="p_heatwave", angles="0 0 0")
x, y = L(b, -60, 980)
V.ent("info_particle_system", (x, y, 120), effect_name="water_splash_02_continuous", start_active="1",
      targetname="p_splash", angles="0 0 0")
x, y = L(b, 0, 500)
light((x, y, 260), "255 240 220 200")
bay_cam(b, "Refraction of the brick backdrop through: glassbrick world brush (left), frosted glass of door02_double, com_shield001a barricade shield, generator tube glass, xen crystal; heatwave sprite (above the door frame, right of centre); fire_medium_heatwave and water splash particles (refract SpriteCard).")

# ---------------------------------------------------------------------------
# N7  ShatteredGlass
# ---------------------------------------------------------------------------
b = B["glass"]
wy = 800
ya, yb = sorted((b["s"] * (HALL + wy), b["s"] * (HALL + wy + 16)))
gy = (ya + yb) / 2
holes = [(-208, -80), (-64, 64), (80, 208)]
z0, z1 = 64, 192
xs = [b["xl"] + 8] + [v for h in holes for v in (b["cx"] + h[0], b["cx"] + h[1])] + [b["xr"] - 8]
for n in range(0, len(xs), 2):
    if xs[n + 1] > xs[n]:
        V.wbox((xs[n], ya, 0), (xs[n + 1], yb, 288), WALL)
for h in holes:
    V.wbox((b["cx"] + h[0], ya, 0), (b["cx"] + h[1], yb, z0), WALL)
    V.wbox((b["cx"] + h[0], ya, z1), (b["cx"] + h[1], yb, 288), WALL)
# The intact face must be glasswindowbreak070a (LightmappedGeneric, $crackmaterial 070b).
# Putting the ShatteredGlass material 070b on the brush itself crashes PC HL2 on first draw
# (its BreakableSurface proxy expects the broken-surface render path).
for n, h in enumerate(holes[:2]):
    gx0, gx1 = b["cx"] + h[0], b["cx"] + h[1]
    V.bent("func_breakable_surf", [((gx0, gy - 2, z0), (gx1, gy + 2, z1),
                                    {"*": NODRAW, "south": "glass/glasswindowbreak070a"})],
           targetname="glass_surf%d" % (n + 1),
           # Corner keys follow Hammer's CMapQuadBounds: the drawn face's winding points
           # 0..3 are lowerleft, lowerright, upperright, upperleft (south face plane order).
           spawnflags="0", fragility="100", surfacetype="0", error="0", material="0",
           health="1", rendercolor="255 255 255", renderamt="255", propdata="0", gibdir="0 0 0",
           pressuredelay="0", explodemagnitude="0", spawnobject="0", explosion="0",
           lowerleft="%g %g %g" % (gx1, gy - 2, z0), lowerright="%g %g %g" % (gx0, gy - 2, z0),
           upperright="%g %g %g" % (gx0, gy - 2, z1), upperleft="%g %g %g" % (gx1, gy - 2, z1))
h = holes[2]
V.bent("func_breakable", [((b["cx"] + h[0], gy - 2, z0), (b["cx"] + h[1], gy + 2, z1), "glass/glasswindow001b")],
       material="0", health="1", spawnflags="0", propdata="0", rendercolor="255 255 255", renderamt="255",
       targetname="glass_plain")
# Pre-crack pane 2 at map start so the ShatteredGlass shader is on screen without shooting.
V.ent("logic_auto", (b["cx"], gy - 64, 32), spawnflags="1",
      outputs=[("OnMapSpawn", "glass_surf2,Shatter,0.5 0.5 20,1,1")])
slab(b, 0, 1150, 480, 300, "brick/brickwall001a", d=16)
x, y = L(b, 0, 1000)
light((x, y, 200), "255 220 180 220")
bay_cam(b, "Left: intact func_breakable_surf (glasswindowbreak070a, LMG translucent + envmap mask). Centre: same pane pre-cracked at spawn (Shatter input) - the cracked panels and edges draw with ShatteredGlass (glasswindowbreak070b) + broken-glass edge materials; the hole pattern is random per run. Right: func_breakable plain translucent pane.", z=64, pitch=4)

# ---------------------------------------------------------------------------
# N8  Monitors / UnlitGeneric / UnlitTwoTexture / MonitorScreen
# ---------------------------------------------------------------------------
b = B["monitors"]
V.ent("point_camera", (1000, 0, 160), angles="5 180 0", targetname="cam_hall", FOV="80",
      UseScreenAspectRatio="0", fogEnable="0", fogColor="0 0 0", fogStart="2048", fogEnd="4096",
      spawnflags="0")
for lx, mat in ((-110, "dev/dev_combinemonitor_1"), (110, "dev/dev_tvmonitor2a")):
    mins, maxs = lbox(b, lx, 1180, 192, 8, 120, 264)
    V.bent("func_monitor", [(mins, maxs, {"*": NODRAW, front(b): mat}, {"fit": {front(b): 256}})],
           target="cam_hall",
           rendercolor="255 255 255", renderamt="255", rendermode="0", disablereceiveshadows="0",
           solidity="0", StartDisabled="0", vrad_brush_cast_shadows="0")
slab(b, -190, 760, 64, 96, "lights/white001")                     # UnlitGeneric (kept low: screens behind)
slab(b, 0, 760, 128, 80, "effects/combinedisplay001a", d=8, z0=0)    # UnlitTwoTexture, no camera
x, y = L(b, 190, 760)
V.ent("prop_dynamic", (x, y, 8), model="models/props_c17/tv_monitor01.mdl", angles="0 %d 0" % facing_yaw(b), solid="6")
x, y = L(b, 0, 500)
light((x, y, 320), "255 245 230 160")
bay_cam(b, "Back wall: left screen dev_combinemonitor_1 (UnlitTwoTexture of _rt_Camera from point_camera cam_hall + scrolling scanlines), right screen dev_tvmonitor2a (MonitorScreen - the port has no MonitorScreen shader). Front, low: lights/white001 (UnlitGeneric, left), combinedisplay001a (UnlitTwoTexture, centre), tv_monitor01 prop (right).", z=64, pitch=4)

# ---------------------------------------------------------------------------
# S1  VertexLitGeneric props
# ---------------------------------------------------------------------------
b = B["props"]
plinths = [(-180, 700), (-60, 700), (60, 700), (180, 700), (-120, 950), (120, 950)]
for lx, ly in plinths:
    mins, maxs = lbox(b, lx, ly, 96, 96, 0, 32)
    V.detail(mins, maxs, TRIM)
yaw = facing_yaw(b)
props = [
    ("prop_static", (-180, 700), 32 + 20, "models/props_c17/furniturestove001a.mdl", {}),
    ("prop_dynamic", (-60, 700), 32 + 6, "models/items/car_battery01.mdl", {"solid": "6"}),   # selfillum + envmap
    ("prop_physics", (60, 700), 32, "models/props_c17/oildrum001.mdl", {"spawnflags": "1"}),
    ("prop_dynamic", (180, 700), 32 + 13, "models/props_c17/cashregister01a.mdl", {"solid": "6"}),
    ("prop_static", (-120, 950), 32, "models/props_c17/display_cooler01a.mdl", {}),            # translucent glass
    ("prop_static", (120, 950), 32, "models/props_combine/combine_intmonitor001.mdl", {}),
]
for cls, (lx, ly), z, mdl, extra in props:
    x, y = L(b, lx, ly)
    V.ent(cls, (x, y, z), model=mdl, angles="0 %d 0" % yaw, skin="0", **extra)
x, y = L(b, 0, 1120)
V.ent("prop_dynamic", (x, y, 0), model="models/antlion.mdl", angles="0 %d 0" % yaw, solid="6",
      DefaultAnim="idle")                                                                 # $phong
bay_cam(b, "Front plinths L->R: stove (prop_static, vrad per-vertex lighting), car battery ($selfillum + $envmap), oil drum (prop_physics), cash register. Back: display cooler (prop_static, translucent glass), combine monitor (prop_static); far back: antlion ($phong). RTT shadows from the sun.", z=80, pitch=10)

# ---------------------------------------------------------------------------
# S2  Characters (Eyes / Eyeball / EyeRefract / EyeGlint / Teeth)
# ---------------------------------------------------------------------------
b = B["faces"]
npcs = [("npc_citizen", -110, {"citizentype": "4", "model": "models/humans/group01/male_07.mdl",
                               "expressiontype": "0"}),
        ("npc_alyx", 0, {"additionalequipment": "0"}),
        ("npc_vortigaunt", 115, {})]
for cls, lx, extra in npcs:
    x, y = L(b, lx, 520)
    V.ent(cls, (x, y, 4), angles="0 %d 0" % facing_yaw(b), spawnflags=str(4 | 128 | 8192 | 16384 | 2),
          targetname="npc_" + cls[4:], sleepstate="0", **extra)
x, y = L(b, 0, 300)
light((x, y, 110), "255 240 225 140")
x, y = L(b, 0, 900)
slab(b, 0, 900, 400, 220, WALL)
bay_cam(b, "Overview L->R: citizen male_07, Alyx, vortigaunt, all facing the camera. Run ai_disable 1 first so they hold still.", ly=300, z=0, pitch=0)
bay_cam(b, "Close-up of citizen male_07: Eyes (eyeball_l/r) + Eyeball iris and EyeGlint, Teeth (mouth) darkening, VertexLitGeneric skin.", lx=-110, ly=472, z=2, pitch=0, key="faces_citizen")
bay_cam(b, "Close-up of Alyx: eyes, $phong face/hair (alyx_faceandhair), teeth.", lx=0, ly=472, z=0, pitch=0, key="faces_alyx")
bay_cam(b, "Close-up of the vortigaunt: EyeRefract main eye (vort_eye) + small eyes, VertexLitGeneric body.", lx=115, ly=465, z=-22, pitch=0, key="faces_vort")

# ---------------------------------------------------------------------------
# S3  Sprites / particles
# ---------------------------------------------------------------------------
b = B["fx"]
x, y = L(b, -150, 700)
V.ent("env_sprite", (x, y, 140), model="sprites/glow01.vmt", rendermode="9", renderamt="255",
      rendercolor="255 200 120", scale="0.6", spawnflags="1", GlowProxySize="4", framerate="10")
x, y = L(b, -150, 820)
V.ent("env_sprite", (x, y, 60), model="sprites/glow01.vmt", rendermode="5", renderamt="200",
      rendercolor="120 180 255", scale="0.4", spawnflags="1", GlowProxySize="2", framerate="10")
x, y = L(b, 0, 900)
V.ent("env_smokestack", (x, y, 0), SmokeMaterial="particle/SmokeStack.vmt", InitialState="1",
      BaseSpread="20", SpreadSpeed="15", Speed="40", StartSize="24", EndSize="40", Rate="16",
      JetLength="300", WindAngle="0", WindSpeed="0", rendercolor="200 200 200", renderamt="255",
      twist="0", roll="10", angles="0 0 0", targetname="smoke")
x, y = L(b, 150, 760)
V.ent("info_particle_system", (x, y, 0), effect_name="fire_small_01", start_active="1",
      targetname="p_fire", angles="0 0 0")   # (fire_medium_01 uses a renderer PC HL2 lacks)
x, y = L(b, 150, 1000)
V.ent("info_particle_system", (x, y, 8), effect_name="fire_small_01", start_active="1",
      targetname="p_embers", angles="0 0 0")
x, y = L(b, 0, 500)
light((x, y, 300), "200 210 255 60")
bay_cam(b, "Dim room. Left: env_sprite glow01 as world-space glow (rendermode 9) and additive (rendermode 5). Centre: env_smokestack with particle/SmokeStack (ParticleSphere). Right: fire_small_01 particle systems, front and back (SpriteCard: fire, smoke, embers).", z=48, pitch=-4)

# ---------------------------------------------------------------------------
# S4  Overlays / decals / cables
# ---------------------------------------------------------------------------
b = B["decals"]


def overlay(mat, cx, cy, size):
    h = size / 2
    sids = []
    for (tx, ty), sid in TILE_TOP.items():
        if tx < cx + h and tx + TILE > cx - h and ty < cy + h and ty + TILE > cy - h:
            sids.append(str(sid))
    V.ent("info_overlay", (cx, cy, 0), material=mat, sides=" ".join(sids), RenderOrder="0",
          StartU="0", EndU="1", StartV="0", EndV="1", BasisOrigin="%g %g 0" % (cx, cy),
          BasisU="1 0 0", BasisV="0 1 0", BasisNormal="0 0 1",
          uv0="%g %g 0" % (-h, -h), uv1="%g %g 0" % (-h, h), uv2="%g %g 0" % (h, h), uv3="%g %g 0" % (h, -h),
          fademindist="-1", fademaxdist="0")


x, y = L(b, -128, 640)
overlay("overlays/puddle001a", x, y, 120)
x, y = L(b, 0, 640)
overlay("overlays/redrunner001a", x, y, 120)
x, y = L(b, 128, 640)
overlay("overlays/shorewave001a", x, y, 120)
# decals on the back wall (inner face at y = Y0 + 16)
wy = b["s"] * (Y1 - T) - b["s"] * 1
for lx, mat in ((-160, "decals/decalgraffiti001a"), (-40, "decals/blood1"), (60, "decals/decalporthole001b"),
                (170, "decals/decalgraffiti003a")):
    V.ent("infodecal", (b["cx"] + b["s"] * lx, wy, 120), texture=mat)
# ropes between poles
for n, (lx0, lx1, mat, slack) in enumerate([(-200, 200, "cable/cable.vmt", 60), (-200, 200, "cable/rope.vmt", 120),
                                            (-200, 200, "cable/chain.vmt", 30), (-200, 200, "cable/cable_lit.vmt", 90)]):
    ly = 760 + 90 * n
    for lx in (lx0, lx1):
        mins, maxs = lbox(b, lx, ly, 12, 12, 0, 220)
        V.detail(mins, maxs, "metal/citadel_metalwall076a")
    xa, ya_ = L(b, lx0 + 8, ly)
    xb, yb_ = L(b, lx1 - 8, ly)
    V.ent("move_rope", (xa, ya_, 210), targetname="rope%d_a" % n, NextKey="rope%d_b" % n,
          RopeMaterial=mat, Width="2" if "chain" not in mat else "4", Slack=str(slack), Subdiv="2",
          Type="0", TextureScale="1", MoveSpeed="64", Collide="0", Barbed="0", Dangling="0", Breakable="0",
          positionInterpolator="2", spawnflags="0")
    V.ent("keyframe_rope", (xb, yb_, 210), targetname="rope%d_b" % n, RopeMaterial=mat,
          Width="2" if "chain" not in mat else "4", Slack=str(slack), Subdiv="2", Type="0",
          TextureScale="1", MoveSpeed="64", Collide="0", Barbed="0", Dangling="0", Breakable="0",
          positionInterpolator="2", spawnflags="0")
bay_cam(b, "Floor overlays (info_overlay): puddle001a, redrunner001a, shorewave001a (UnlitTwoTexture overlay). Back wall infodecals: graffiti (LMG decal), blood1 (DecalModulate), porthole (DecalBaseTimesLightmapAlphaBlendSelfIllum), graffiti 003a. Ropes front->back: cable, rope, chain, cable_lit (Cable shader).", z=96, pitch=14)
bay_cam(b, "Back wall infodecals close up, L->R: decalgraffiti001a (LMG decal), blood1 (DecalModulate - darkens), decalporthole001b (DecalBaseTimesLightmapAlphaBlendSelfIllum - lit porthole), decalgraffiti003a.", ly=1000, z=56, pitch=0, key="decals_wall")

# ---------------------------------------------------------------------------
# S5  Lights
# ---------------------------------------------------------------------------
b = B["lights"]
for lx, ly in ((-150, 760), (0, 760), (150, 760), (0, 1050)):
    mins, maxs = lbox(b, lx, ly, 48, 48, 0, 160)
    V.detail(mins, maxs, TRIM)
x, y = L(b, -150, 700)
light((x, y, 370), "255 255 255 600", kind="light_spot", angles="-90 0 0", pitch="-90",
      _cone="40", _inner_cone="25", _exponent="1", _distance="0")
x, y = L(b, 0, 680)
light((x, y, 200), "80 140 255 400")
x, y = L(b, 150, 680)
V.ent("light_dynamic", (x, y, 140), _light="255 140 40 200", brightness="4", distance="300",
      _cone="45", _inner_cone="30", pitch="-90", angles="-90 0 0", spawnflags="0", style="0",
      spotlight_radius="96", targetname="dlight")
x, y = L(b, 0, 960)
light((x, y, 80), "255 60 60 300", style="10")                              # flickering style
mins, maxs = lbox(b, 0, 450, 128, 32, WALLH - 8, WALLH)
V.detail(mins, maxs, {"*": TRIM, "bottom": "lights/fluorescentcool001a"})   # texlight panel
bay_cam(b, "Pillars lit by: white light_spot from above (left), blue point light (centre), orange light_dynamic (right, per-pixel/vertex dynamic), red flickering style-10 light (back), fluorescent texlight in the ceiling near the door.", z=64, pitch=6)

# ---------------------------------------------------------------------------
# S6  Flashlight / env_projectedtexture
# ---------------------------------------------------------------------------
b = B["flash"]
for lx, ly, h in ((-150, 700, 96), (-60, 820, 160), (60, 700, 64), (150, 900, 128)):
    mins, maxs = lbox(b, lx, ly, 56, 56, 0, h)
    V.detail(mins, maxs, WALL)
x, y = L(b, -100, 1000)
V.ent("prop_physics", (x, y, 20), model="models/props_junk/wood_crate001a.mdl", angles="0 15 0", spawnflags="1")
x, y = L(b, 100, 1050)
V.ent("prop_dynamic", (x, y, 0), model="models/combine_soldier.mdl", angles="0 %d 0" % facing_yaw(b),
      solid="6", DefaultAnim="idle_unarmed")
x, y = L(b, 200, 450)
tx, ty = L(b, -30, 850)
pyaw = math.degrees(math.atan2(ty - y, tx - x)) % 360
ppitch = math.degrees(math.atan2(300 - 60, math.hypot(tx - x, ty - y)))
V.ent("env_projectedtexture", (x, y, 300), angles="%.1f %.1f 0" % (ppitch, pyaw),
      targetname="ptex", lightfov="70", nearz="4", farz="900", enableshadows="1", shadowquality="1",
      lightonlytarget="0", lightworld="1", lightcolor="255 255 255 255", cameraspace="0",
      texturename="effects/flashlight001", spawnflags="1")
bay_cam(b, "Dark room: env_projectedtexture from the upper right (flashlight001 cookie, shadows from pillars/soldier). The tour also turns the player flashlight on here (impulse 100) - compare flashlight falloff, shadow and the lmflashlight/vlflashlight passes.", z=40, pitch=6)

# ---------------------------------------------------------------------------
# S7  Physics / door / ladder / brush entities
# ---------------------------------------------------------------------------
b = B["physics"]
for row in range(3):
    for col in range(3 - row):
        x, y = L(b, -190 + 42 * col + 21 * row, 700)
        V.ent("prop_physics", (x, y, 20 + 41 * row), model="models/props_junk/wood_crate001a.mdl",
              angles="0 %d 0" % facing_yaw(b), spawnflags="1")
for n, lx in enumerate((-40, -10, 20)):
    x, y = L(b, lx, 650)
    V.ent("prop_physics", (x, y, 8), model="models/props_junk/watermelon01.mdl" if n == 0 else
          "models/props_junk/glassbottle01a.mdl", angles="0 0 0", spawnflags="1")
x, y = L(b, 60, 640)
V.ent("prop_ragdoll", (x, y, 2), model="models/humans/corpse1.mdl", angles="0 0 0", spawnflags="4")
# door frame + func_door (moves up)
ya, yb = sorted((b["s"] * (HALL + 880), b["s"] * (HALL + 896)))
dx = b["cx"] - 40
V.wbox((dx - 80, ya, 0), (dx - 48, yb, 192), WALL)
V.wbox((dx + 48, ya, 0), (dx + 80, yb, 192), WALL)
V.wbox((dx - 48, ya, 144), (dx + 48, yb, 192), WALL)
V.bent("func_door", [((dx - 48, ya + 4, 0), (dx + 48, yb - 4, 144), "metal/citadel_metalwall072a")],
       targetname="door1", movedir="-90 0 0", speed="80", wait="-1", lip="8", spawnflags="256",
       rendercolor="255 255 255", renderamt="255", locked_sound="", noise1="", noise2="",
       forceclosed="0", ignoredebris="1", dmg="0", health="0", loopmovesound="0")
# ladder up to a platform
px0, px1 = b["xr"] - 136, b["xr"] - 8
pya, pyb = sorted((b["s"] * (HALL + 900), b["s"] * (Y1 - T)))
V.detail((px0, pya, 184), (px1, pyb, 192), TRIM)
edge = pyb if b["s"] < 0 else pya
ly0, ly1 = sorted((edge, edge + b["s"] * -8))
V.wbox((px0 + 40, ly0, 0), (px0 + 88, ly1, 192), LADDER)
ga, gb = sorted((edge, edge + b["s"] * -2))
V.detail((px0 + 40, ga, 0), (px0 + 88, gb, 184), {"*": "metal/metalgrate001a"})
# func_illusionary sign + func_brush
x, y = L(b, 150, 700)
V.bent("func_illusionary", [((x - 48, y - 4, 200), (x + 48, y + 4, 260), "building_template/building_template029o")],
       rendercolor="255 255 255", renderamt="255", rendermode="0", disablereceiveshadows="0")
V.bent("func_brush", [((x - 24, y - 24, 0), (x + 24, y + 24, 48), "brick/brickwall001a")],
       targetname="fbrush", Solidity="0", StartDisabled="0", spawnflags="2", rendercolor="255 255 255",
       renderamt="255", rendermode="0", vrad_brush_cast_shadows="1")
bay_cam(b, "Crate pyramid (prop_physics, asleep), watermelon + bottles (breakable), corpse prop_ragdoll, func_door in a frame (ent_fire door1 open), ladder (toolsinvisibleladder + metalgrate001a) to a platform, func_illusionary sign above a func_brush block.", z=96, pitch=12)

# ---------------------------------------------------------------------------
# S8  Stock shaders the port does not register
# ---------------------------------------------------------------------------
b = B["unsup"]
unsup = ["dev/dev_camo", "shadertest/cloud", "shadertest/gooinglass", "shadertest/camo",
         "shadertest/basetimeslightmapwet", "shadertest/basetimeslightmaptimes2detail"]
for n, m in enumerate(unsup):
    lx = -200 + 80 * n
    slab(b, lx, 900, 72, 200, m, z0=0)
x, y = L(b, 0, 650)
V.ent("env_sprite", (x, y, 96), model="sprites/predator.vmt", rendermode="0", renderamt="255",
      rendercolor="255 255 255", scale="1", spawnflags="1", GlowProxySize="2", framerate="10")
x, y = L(b, 0, 450)
light((x, y, 260), "255 245 230 160")
bay_cam(b, "Panels L->R use shaders the port has no implementation for: BaseTimesMod2xEnvMap (dev_camo), Cloud, GooInGlass, Camo, BaseTimesLightmapWet, BaseTimesLightmapTimesDetail; front: env_sprite with sprites/predator (Predator). Expect fallback/error material on HL2U; some may not draw on PC either.", z=64, pitch=6)

# ---------------------------------------------------------------------------
# Write files
# ---------------------------------------------------------------------------
V.write(os.path.join(HERE, "hl2u_testmap.vmf"), {
    "skyname": "sky_day01_01",
    "detailmaterial": "detail/detailsprites",
    "detailvbsp": "detail.vbsp",
    "maxpropscreenwidth": "-1",
    "maxblobcount": "250",
    "comment": "HL2U shader/feature comparison map - generated by tools/testmap/gen_testmap.py",
})

ORDER = ["hall_sun", "sky", "sky_up"] + [b["key"] for b in BAYS]
order_of = {k: n for n, k in enumerate(ORDER)}
CAMERAS.sort(key=lambda c: (order_of.get(c[0], order_of.get(c[0].split("_")[0], 99)), c[0]))


def setpos(c):
    return "setpos %g %g %g; setang %g %g 0" % (c[1], c[2], c[3], c[4], c[5])


with open(os.path.join(HERE, "camera_positions.txt"), "w", newline="\n") as f:
    f.write("# hl2u_testmap comparison cameras - generated by gen_testmap.py\n"
            "# setpos is the player origin (feet); with noclip the eye is 64 units higher.\n"
            "# Use noclip (sv_cheats 1) so the camera does not fall; fov 75 on PC (default).\n\n")
    for c in CAMERAS:
        f.write("[bay_%s]\n%s\n# %s\n\n" % (c[0], setpos(c), c[6]))

with open(os.path.join(HERE, "pc_tour.cfg"), "w", newline="\n") as f:
    f.write("// hl2u_testmap PC tour - generated by gen_testmap.py\n"
            "// Copy to hl2\\cfg\\, then in the console: map hl2u_testmap ; (wait for load) ; exec pc_tour\n"
            "// Press F8 to step to the next bay (F8 is rebound by this cfg). Each step teleports,\n"
            "// waits ~3 s, echoes bay_<name> and takes a jpeg (hl2\\screenshots). Type hl2u_auto0\n"
            "// instead to run the whole tour unattended. Cheat commands need the map loaded first.\n"
            "sv_cheats 1\nnoclip\nai_disable 1\nr_drawviewmodel 0\n")
    n = len(CAMERAS)
    for i, c in enumerate(CAMERAS):
        nxt = "hl2u_step%d" % (i + 1) if i + 1 < n else "hl2u_step0"
        extra = ""
        if c[0] == "flash":
            extra = "; impulse 100"
        if CAMERAS[i - 1][0] == "flash" and i > 0:
            extra += "; impulse 100"
        f.write('alias hl2u_step%d "%s%s; wait 180; echo bay_%s; jpeg; bind F8 %s"\n'
                % (i, setpos(c), extra, c[0], nxt))
    f.write('bind F8 hl2u_step0\necho "pc_tour: press F8 to step through %d cameras"\n' % n)
    f.write("// Unattended: hl2u_auto0 - one bay every ~360 frames (6 s at 60 fps).\n")
    for i, c in enumerate(CAMERAS):
        extra = "; impulse 100" if c[0] == "flash" else ""
        if i > 0 and CAMERAS[i - 1][0] == "flash":
            extra += "; impulse 100"
        nxt = "; hl2u_auto%d" % (i + 1) if i + 1 < n else "; echo bay_tour_done"
        f.write('alias hl2u_auto%d "%s%s; wait 180; echo bay_%s; jpeg; wait 180%s"\n' % (i, setpos(c), extra, c[0], nxt))

with open(os.path.join(HERE, "wiiu_cmdscript.txt"), "w", newline="\n") as f:
    f.write("# hl2u_testmap tour for the HL2U engine path - generated by gen_testmap.py\n"
            "# Card: sd:/wiiu/hl2u/wiiu_cmdscript.txt ; hl2u_map.txt: hl2u_testmap engine cmdscript wiiu_cmdscript.txt\n"
            "# Format: <seconds since in-game> <console command>. One bay every 8 s; the echo\n"
            "# bay_<name> line comes 3 s after each setpos so shots can be keyed off it.\n")
    t = 4.0
    f.write("%g sv_cheats 1\n%g noclip\n%g ai_disable 1\n%g r_drawviewmodel 0\n" % (t, t + 0.5, t + 1.0, t + 1.5))
    t = 8.0
    for c in CAMERAS:
        f.write("# %s\n" % c[0])
        pre = ""
        if c[0] == "flash":
            f.write("%g impulse 100\n" % (t - 0.5))
        f.write("%g setpos %g %g %g\n" % (t, c[1], c[2], c[3]))
        f.write("%g setang %g %g 0\n" % (t + 0.1, c[4], c[5]))
        f.write("%g echo bay_%s\n" % (t + 3.0, c[0]))
        if c[0] == "flash":
            f.write("%g impulse 100\n" % (t + 6.0))
        t += 8.0
    f.write("%g echo bay_tour_done\n" % t)

print("wrote vmf with %d world solids, %d entities, %d cameras" % (len(V.world), len(V.ents), len(CAMERAS)))
