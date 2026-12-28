"""A small software rasteriser: perspective projection, z-buffer, per-pixel
Blinn-Phong shading, shadow maps for the key light, supersampled anti-aliasing
and a filmic tone map.

Everything is numpy + a Python loop over triangles, which is fine for the
scene sizes PRISM deals with (a few thousand triangles after optimisation).
"""

from __future__ import annotations

import math
import time
from dataclasses import dataclass, field

import numpy as np

from .mesh import Mesh
from .png import write_png


@dataclass
class Material:
    color: tuple[float, float, float] = (0.72, 0.74, 0.78)
    spec: float = 0.35
    shine: float = 24.0
    emissive: float = 0.0


@dataclass
class SunLight:
    direction: tuple[float, float, float] = (-0.4, -1.0, -0.6)  # travel direction
    color: tuple[float, float, float] = (1.0, 0.96, 0.90)
    intensity: float = 1.0
    shadow: bool | None = None   # None = runtime picks the brightest sun


@dataclass
class PointLight:
    at: tuple[float, float, float] = (2.0, 2.0, 2.0)
    color: tuple[float, float, float] = (0.6, 0.75, 1.0)
    power: float = 4.0


@dataclass
class SceneObject:
    mesh: Mesh
    material: Material = field(default_factory=Material)
    name: str = "object"


@dataclass
class Scene:
    width: int = 640
    height: int = 360
    aa: int = 2
    bg: tuple[float, float, float] = (0.05, 0.06, 0.08)
    eye: tuple[float, float, float] = (0.0, 1.6, 4.2)
    look: tuple[float, float, float] = (0.0, 0.0, 0.0)
    up: tuple[float, float, float] = (0.0, 1.0, 0.0)
    fov: float = 40.0
    suns: list[SunLight] = field(default_factory=list)
    points: list[PointLight] = field(default_factory=list)
    objects: list[SceneObject] = field(default_factory=list)
    shadow_res: int = 512


_DEBUG_BUFFERS: dict = {}
DEBUG = False   # keep z-buffer / triangle-id / world-position buffers for inspection


def _norm(v: np.ndarray) -> np.ndarray:
    n = float(np.linalg.norm(v))
    return v / n if n > 0 else v


def _background(bg, W: int, H: int) -> np.ndarray:
    """A soft vertical gradient plus a corner vignette: cheap, and it makes a
    flat fill look like a studio backdrop."""
    base = np.array(bg, dtype=np.float64)
    ys = np.linspace(0.0, 1.0, H)[:, None, None]
    img = base[None, None, :] * (0.55 + 0.75 * (1.0 - ys) ** 0.9)
    xs = np.linspace(-1.0, 1.0, W)[None, :]
    yy = np.linspace(-1.0, 1.0, H)[:, None]
    vign = 1.0 - 0.22 * np.clip((xs ** 2 + yy ** 2) * 0.6 - 0.25, 0.0, 1.0)
    return np.clip(img * vign[:, :, None], 0.0, 1.0) * np.ones((H, W, 1))


def _view_basis(scene: Scene):
    eye = np.array(scene.eye, dtype=np.float64)
    look = np.array(scene.look, dtype=np.float64)
    up = np.array(scene.up, dtype=np.float64)
    f = _norm(look - eye)
    s = np.cross(f, up)
    if np.linalg.norm(s) < 1e-9:
        s = np.array([1.0, 0.0, 0.0])
    s = _norm(s)
    u = np.cross(s, f)
    return eye, s, u, f


def _clip_near(tri: list[tuple[np.ndarray, np.ndarray, np.ndarray]], near: float):
    """Sutherland-Hodgman clip of a triangle against camera-space z >= near.
    Each vertex carries (camera position, world position, shading normal)."""
    out = []
    n = len(tri)
    for i in range(n):
        cur = tri[i]
        nxt = tri[(i + 1) % n]
        ci, ni = cur[0][2] >= near, nxt[0][2] >= near
        if ci:
            out.append(cur)
        if ci != ni:
            t = (near - cur[0][2]) / (nxt[0][2] - cur[0][2])
            out.append(tuple(cur[j] + (nxt[j] - cur[j]) * t for j in range(3)))
    return out


# ---------------------------------------------------------------- shadow maps


@dataclass
class ShadowMap:
    depth: np.ndarray          # (res, res) light-space depth, +inf = empty
    right: np.ndarray
    up: np.ndarray
    fwd: np.ndarray            # light travel direction
    centre: np.ndarray
    extent: float
    bias: float
    res: int

    def lookup(self, pos: np.ndarray, nrm: np.ndarray | None = None) -> np.ndarray:
        """1.0 = lit, 0.0 = fully shadowed, with 4-tap PCF and a normal offset.
        Offsetting the receiving surface along its own normal by a texel or two
        is what keeps large flat receivers from shadow-acne-ing themselves."""
        if nrm is not None:
            pos = pos + nrm * (2.0 * self.extent / self.res * 2.0)
        d = pos - self.centre
        u = (d @ self.right) / self.extent * 0.5 + 0.5
        v = (d @ self.up) / self.extent * 0.5 + 0.5
        depth = d @ self.fwd
        xi = np.clip((u * self.res).astype(np.int64), 0, self.res - 1)
        yi = np.clip((v * self.res).astype(np.int64), 0, self.res - 1)
        inside = (u >= 0.0) & (u <= 1.0) & (v >= 0.0) & (v <= 1.0)
        lit = np.zeros(pos.shape[0])
        taps = 0
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                sx = np.clip(xi + dx, 0, self.res - 1)
                sy = np.clip(yi + dy, 0, self.res - 1)
                stored = self.depth[sy, sx]
                lit += (depth <= stored + self.bias)
                taps += 1
        lit = lit / taps
        return np.where(inside, lit, 1.0)


def _build_shadow_map(world_tris: np.ndarray, direction, res: int) -> ShadowMap:
    fwd = _norm(np.array(direction, dtype=np.float64))          # light travel dir
    ref = np.array([0.0, 1.0, 0.0])
    if abs(float(np.dot(ref, fwd))) > 0.95:
        ref = np.array([1.0, 0.0, 0.0])
    right = _norm(np.cross(ref, fwd))
    up = np.cross(fwd, right)

    flat = world_tris.reshape(-1, 3)
    centre = (flat.min(axis=0) + flat.max(axis=0)) * 0.5
    rel = flat - centre
    ru = rel @ right
    uu = rel @ up
    extent = max(float(np.max(np.abs(ru))), float(np.max(np.abs(uu)))) * 1.05 + 1e-6
    depth = np.full((res, res), np.inf)

    for tri in world_tris:
        d = tri - centre
        su = (d @ right) / extent * 0.5 + 0.5
        sv = (d @ up) / extent * 0.5 + 0.5
        sz = d @ fwd
        xs = su * res
        ys = sv * res
        x0 = max(int(math.floor(xs.min())), 0)
        x1 = min(int(math.ceil(xs.max())), res - 1)
        y0 = max(int(math.floor(ys.min())), 0)
        y1 = min(int(math.ceil(ys.max())), res - 1)
        if x0 > x1 or y0 > y1:
            continue
        area = (xs[1] - xs[0]) * (ys[2] - ys[0]) - (xs[2] - xs[0]) * (ys[1] - ys[0])
        if abs(area) < 1e-12:
            continue
        inv_area = 1.0 / area
        gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        e0x, e0y = xs[2] - xs[1], ys[2] - ys[1]
        w0 = (e0x * (gy - ys[1]) - (gx - xs[1]) * e0y) * inv_area
        e1x, e1y = xs[0] - xs[2], ys[0] - ys[2]
        w1 = (e1x * (gy - ys[2]) - (gx - xs[2]) * e1y) * inv_area
        w2 = 1.0 - w0 - w1
        inside = (w0 >= -1e-9) & (w1 >= -1e-9) & (w2 >= -1e-9)
        if not inside.any():
            continue
        zz = w0 * sz[0] + w1 * sz[1] + w2 * sz[2]
        block = depth[y0:y1 + 1, x0:x1 + 1]
        better = inside & (zz < block)
        block[better] = zz[better]

    span = float(np.max(flat @ fwd) - np.min(flat @ fwd)) + 1e-6
    return ShadowMap(depth=depth, right=right, up=up, fwd=fwd, centre=centre,
                     extent=extent, bias=span * 0.004 + 1e-4, res=res)


# ----------------------------------------------------------------- renderer


def render_scene(scene: Scene, verbose: bool = False) -> dict:
    t0 = time.time()
    S = max(1, int(scene.aa))
    W, H = int(scene.width) * S, int(scene.height) * S
    img = _background(scene.bg, W, H)
    zbuf = np.full((H, W), np.inf)
    tid = np.full((H, W), -1, dtype=np.int32) if DEBUG else None
    posbuf = np.zeros((H, W, 3)) if DEBUG else None
    eye, right, up, fwd = _view_basis(scene)
    focal = 0.5 * H / math.tan(math.radians(scene.fov) * 0.5)   # vertical FOV
    cx, cy = W * 0.5, H * 0.5
    near = 0.05

    suns = scene.suns or [SunLight()]
    sun_data = []
    for s in suns:
        ldir = -_norm(np.array(s.direction, dtype=np.float64))
        sun_data.append([ldir, np.array(s.color, dtype=np.float64), float(s.intensity), s.shadow, None])

    points = [(np.array(p.at, dtype=np.float64), np.array(p.color, dtype=np.float64), float(p.power))
              for p in scene.points]

    # --- shadow maps (one per shadow-casting sun, keyed by insertion order)
    caster_idx = [i for i, s in enumerate(sun_data) if s[3]]
    if caster_idx and scene.objects:
        world_tris = []
        for obj in scene.objects:
            if obj.mesh.ntris == 0:
                continue
            world_tris.append(obj.mesh.verts[obj.mesh.faces])
        if world_tris:
            tris = np.concatenate(world_tris, axis=0)
            for i in caster_idx:
                sun_data[i][4] = _build_shadow_map(tris, sun_data[i][0] * -1.0, scene.shadow_res)

    tris_drawn = 0
    tris_total = 0

    for obj in scene.objects:
        mesh = obj.mesh
        if mesh.nverts == 0 or mesh.ntris == 0:
            continue
        mat = obj.material
        base = np.array(mat.color, dtype=np.float64)
        vn, fn = mesh.vertex_normals(getattr(mesh, "crease", 40.0))
        crease_cos = math.cos(math.radians(getattr(mesh, "crease", 40.0)))

        corner_normals = np.empty((mesh.ntris, 3, 3))
        for k in range(3):
            vnorm = vn[mesh.faces[:, k]]
            smooth_enough = np.einsum("ij,ij->i", vnorm, fn) >= crease_cos
            corner_normals[:, k] = np.where(smooth_enough[:, None], vnorm, fn)

        P = mesh.verts
        cam = np.empty_like(P)
        cam[:, 0] = (P - eye) @ right
        cam[:, 1] = (P - eye) @ up
        cam[:, 2] = (P - eye) @ fwd

        for fidx in range(mesh.ntris):
            tris_total += 1
            ia, ib, ic = mesh.faces[fidx]
            n0, n1, n2 = corner_normals[fidx]
            # decide "which side is the camera on" once per triangle; doing it
            # per pixel makes grazing-angle normals flicker and leaves rings
            centre = (P[ia] + P[ib] + P[ic]) / 3.0
            geo = np.cross(P[ib] - P[ia], P[ic] - P[ia])
            if float(np.dot(geo, eye - centre)) < 0.0:
                n0, n1, n2 = -n0, -n1, -n2
            poly = [(cam[ia], P[ia], n0), (cam[ib], P[ib], n1), (cam[ic], P[ic], n2)]
            if poly[0][0][2] < near or poly[1][0][2] < near or poly[2][0][2] < near:
                poly = _clip_near(poly, near)
                if len(poly) < 3:
                    continue

            for k in range(1, len(poly) - 1):
                a, b, c = poly[0], poly[k], poly[k + 1]
                zs = (a[0][2], b[0][2], c[0][2])
                inv_z = (1.0 / zs[0], 1.0 / zs[1], 1.0 / zs[2])
                sx = [cx + focal * p[0][0] * inv_z[i] for i, p in enumerate((a, b, c))]
                sy = [cy - focal * p[0][1] * inv_z[i] for i, p in enumerate((a, b, c))]

                area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0])
                if abs(area) < 1e-9:
                    continue
                inv_area = 1.0 / area

                x0 = max(int(math.floor(min(sx))), 0)
                x1 = min(int(math.ceil(max(sx))), W - 1)
                y0 = max(int(math.floor(min(sy))), 0)
                y1 = min(int(math.ceil(max(sy))), H - 1)
                if x0 > x1 or y0 > y1:
                    continue
                tris_drawn += 1

                xs = np.arange(x0, x1 + 1, dtype=np.float64) + 0.5
                ys = np.arange(y0, y1 + 1, dtype=np.float64) + 0.5
                gx, gy = np.meshgrid(xs, ys)

                e0x, e0y = sx[2] - sx[1], sy[2] - sy[1]
                w0 = (e0x * (gy - sy[1]) - (gx - sx[1]) * e0y) * inv_area
                e1x, e1y = sx[0] - sx[2], sy[0] - sy[2]
                w1 = (e1x * (gy - sy[2]) - (gx - sx[2]) * e1y) * inv_area
                w2 = 1.0 - w0 - w1
                inside = (w0 >= -1e-9) & (w1 >= -1e-9) & (w2 >= -1e-9)
                if not inside.any():
                    continue

                iz = w0 * inv_z[0] + w1 * inv_z[1] + w2 * inv_z[2]
                zz = 1.0 / iz
                sub = zbuf[y0:y1 + 1, x0:x1 + 1]
                closer = inside & (zz < sub)
                if not closer.any():
                    continue
                sub[closer] = zz[closer]
                if DEBUG:
                    tid[y0:y1 + 1, x0:x1 + 1][closer] = fidx

                def interp(attr_a, attr_b, attr_c):
                    return (w0 * (attr_a * inv_z[0]) + w1 * (attr_b * inv_z[1])
                            + w2 * (attr_c * inv_z[2])) * zz

                # a[1] is the *world* position, so lighting happens in world space
                pos = np.stack([interp(a[1][d], b[1][d], c[1][d]) for d in range(3)], axis=-1)
                nrm = np.stack([interp(a[2][d], b[2][d], c[2][d]) for d in range(3)], axis=-1)
                ln = np.linalg.norm(nrm, axis=-1, keepdims=True)
                ln[ln == 0] = 1.0
                nrm = nrm / ln

                if DEBUG:
                    posbuf[y0:y1 + 1, x0:x1 + 1][closer] = pos[closer]
                col = _shade(pos[closer], nrm[closer], base, mat, sun_data, points, eye)
                img[y0:y1 + 1, x0:x1 + 1][closer] = col

    # filmic tone map (Narkowicz ACES fit) + gamma + downsample
    img = np.clip(img * 1.05, 0.0, None)
    img = (img * (2.51 * img + 0.03)) / (img * (2.43 * img + 0.59) + 0.14)
    img = np.clip(img, 0.0, 1.0)
    img = np.power(img, 1.0 / 2.2)
    if S > 1:
        img = img.reshape(scene.height, S, scene.width, S, 3).mean(axis=(1, 3))
    out = np.clip(img * 255.0 + 0.5, 0, 255).astype(np.uint8)
    elapsed = time.time() - t0
    if DEBUG:
        _DEBUG_BUFFERS.update(zbuf=zbuf, tid=tid, img=img, pos=posbuf)
    return {
        "image": out,
        "seconds": elapsed,
        "triangles": tris_total,
        "rasterized": tris_drawn,
        "resolution": (scene.width, scene.height),
        "samples": S * S,
        "shadows": len(caster_idx),
    }


def _shade(pos: np.ndarray, nrm: np.ndarray, base: np.ndarray, mat: Material,
           suns, points, eye: np.ndarray) -> np.ndarray:
    if pos.shape[0] == 0:
        return np.zeros((0, 3))
    view = eye[None, :] - pos
    vlen = np.linalg.norm(view, axis=1, keepdims=True)
    vlen[vlen == 0] = 1.0
    view = view / vlen

    # hemispheric ambient: cool from above, dark from below
    sky = np.array([0.115, 0.145, 0.205])
    ground = np.array([0.028, 0.026, 0.030])
    t = (nrm[:, 1] * 0.5 + 0.5)[:, None]
    col = base[None, :] * (ground[None, :] * (1 - t) + sky[None, :] * t)

    shine = max(1.0, float(mat.shine))
    for ldir, lcol, lint, _shadow, shadow_map in suns:
        raw = nrm @ ldir
        lit = np.ones(pos.shape[0])
        if shadow_map is not None:
            lit = shadow_map.lookup(pos, nrm)
        lam = (np.clip(raw, 0.0, None) + 0.10 * np.clip((raw + 0.35) / 1.35, 0.0, None)) * lit
        col = col + base[None, :] * lcol[None, :] * (lam * lint)[:, None]
        half = ldir[None, :] + view
        hlen = np.linalg.norm(half, axis=1, keepdims=True)
        hlen[hlen == 0] = 1.0
        spec = np.clip(np.einsum("ij,ij->i", nrm, half / hlen), 0.0, None) ** shine
        col = col + lcol[None, :] * (spec * mat.spec * lint * lit * (raw > 0))[:, None]

    for pos_l, lcol, power in points:
        d = pos_l[None, :] - pos
        dist2 = np.einsum("ij,ij->i", d, d)
        dist = np.sqrt(dist2)[:, None]
        ldir = d / np.maximum(dist, 1e-6)
        lam = np.clip(np.einsum("ij,ij->i", nrm, ldir), 0.0, None)
        atten = power / (1.0 + dist2)[:, None]
        col = col + base[None, :] * lcol[None, :] * (lam[:, None] * atten)
        half = ldir + view
        hlen = np.linalg.norm(half, axis=1, keepdims=True)
        hlen[hlen == 0] = 1.0
        spec = np.clip(np.einsum("ij,ij->i", nrm, half / hlen), 0.0, None) ** shine
        col = col + lcol[None, :] * (spec[:, None] * atten * mat.spec * (lam > 0)[:, None])

    if mat.emissive:
        col = col + base[None, :] * float(mat.emissive)
    return col


def render_to_file(scene: Scene, path: str, verbose: bool = False) -> dict:
    info = render_scene(scene, verbose=verbose)
    write_png(path, info["image"])
    info["path"] = path
    return info
