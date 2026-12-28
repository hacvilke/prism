"""Geometry optimization passes.

Every pass mutates a Mesh in place and returns a short human-readable report.
`optimize` in a .prism file is just a pipeline of these.
"""

from __future__ import annotations

import heapq
import math
from typing import Callable

import numpy as np

from .mesh import Mesh


# --------------------------------------------------------------------- weld


def weld(mesh: Mesh, eps: float = 1e-4) -> str:
    """Merge vertices closer than `eps`, drop degenerate and duplicate faces."""
    eps = float(eps)
    if eps <= 0:
        raise ValueError("weld needs a positive epsilon, e.g. weld(1e-4)")
    cell = eps
    grid: dict[tuple[int, int, int], list[int]] = {}
    remap = np.empty(mesh.nverts, dtype=np.int64)
    new_verts: list[np.ndarray] = []
    inv = 1.0 / cell
    for i, p in enumerate(mesh.verts):
        c = (int(math.floor(p[0] * inv)), int(math.floor(p[1] * inv)), int(math.floor(p[2] * inv)))
        found = -1
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                for dz in (-1, 0, 1):
                    for j in grid.get((c[0] + dx, c[1] + dy, c[2] + dz), ()):
                        if abs(new_verts[j][0] - p[0]) <= eps and abs(new_verts[j][1] - p[1]) <= eps \
                                and abs(new_verts[j][2] - p[2]) <= eps:
                            found = j
                            break
                    if found >= 0:
                        break
                if found >= 0:
                    break
            if found >= 0:
                break
        if found >= 0:
            remap[i] = found
        else:
            idx = len(new_verts)
            new_verts.append(np.array(p, dtype=np.float64))
            remap[i] = idx
            grid.setdefault(c, []).append(idx)

    seen: set[tuple[int, int, int]] = set()
    keep: list[tuple[int, int, int]] = []
    degenerate = 0
    duplicates = 0
    areas_before = _face_areas(mesh)
    thr = _sliver_threshold(mesh)
    for fidx, (a, b, c) in enumerate(mesh.faces):
        t = (int(remap[a]), int(remap[b]), int(remap[c]))
        if len(set(t)) < 3 or areas_before[fidx] <= thr:
            degenerate += 1
            continue
        key = tuple(sorted(t))
        if key in seen:
            duplicates += 1
            continue
        seen.add(key)
        keep.append(t)

    used = sorted({i for f in keep for i in f})
    compact = {old: new for new, old in enumerate(used)}
    mesh.verts = np.array([new_verts[i] for i in used], dtype=np.float64).reshape(-1, 3)
    mesh.faces = np.array([[compact[i] for i in f] for f in keep], dtype=np.int64).reshape(-1, 3)
    parts = []
    if degenerate:
        parts.append(f"{degenerate} degenerate")
    if duplicates:
        parts.append(f"{duplicates} duplicate")
    extra = (", dropped " + " + ".join(parts) + " faces") if parts else ""
    return f"weld({eps:g}) -> {mesh.nverts} verts{extra}"


def _sliver_threshold(mesh: Mesh) -> float:
    """Faces thinner than this are numerically worthless: they produce
    z-fighting and stray pixels, never picture."""
    lo, hi = mesh.bounds()
    extent = float(np.max(hi - lo)) if mesh.nverts else 1.0
    return max(extent, 1e-6) ** 2 * 1e-10


def _face_areas(mesh: Mesh) -> np.ndarray:
    v, f = mesh.verts, mesh.faces
    a, b, c = v[f[:, 0]], v[f[:, 1]], v[f[:, 2]]
    return np.linalg.norm(np.cross(b - a, c - a), axis=1) * 0.5


def dedupe(mesh: Mesh) -> str:
    """Remove duplicate triangles and degenerate faces without welding."""
    seen: set[tuple[int, int, int]] = set()
    keep = []
    dropped = 0
    areas = _face_areas(mesh)
    thr = _sliver_threshold(mesh)
    for fidx, (a, b, c) in enumerate(mesh.faces):
        t = (int(a), int(b), int(c))
        if len(set(t)) < 3 or areas[fidx] <= thr:
            dropped += 1
            continue
        key = tuple(sorted(t))
        if key in seen:
            dropped += 1
            continue
        seen.add(key)
        keep.append(t)
    mesh.faces = np.array(keep, dtype=np.int64).reshape(-1, 3)
    return f"dedupe() -> {mesh.ntris} tris ({dropped} removed)"


# ------------------------------------------------------------------- orient


def orient(mesh: Mesh) -> str:
    """Make triangle winding consistent across the surface, then point outward."""
    faces = [list(map(int, f)) for f in mesh.faces]
    edge_map: dict[tuple[int, int], list[int]] = {}
    for fid, (a, b, c) in enumerate(faces):
        for u, v in ((a, b), (b, c), (c, a)):
            edge_map.setdefault((min(u, v), max(u, v)), []).append(fid)

    def same_direction(f: list[int], u: int, v: int) -> bool:
        """True if the face currently traverses u -> v."""
        for a, b in ((f[0], f[1]), (f[1], f[2]), (f[2], f[0])):
            if a == u and b == v:
                return True
        return False

    flipped = 0
    visited = [False] * len(faces)
    for seed in range(len(faces)):
        if visited[seed]:
            continue
        visited[seed] = True
        stack = [seed]
        while stack:
            fid = stack.pop()
            a, b, c = faces[fid]
            for u, v in ((a, b), (b, c), (c, a)):
                for nfid in edge_map.get((min(u, v), max(u, v)), ()):
                    if nfid == fid or visited[nfid]:
                        continue
                    # neighbours must traverse the shared edge in opposite directions
                    if same_direction(faces[nfid], u, v):
                        faces[nfid] = list(reversed(faces[nfid]))
                        flipped += 1
                    visited[nfid] = True
                    stack.append(nfid)

    mesh.faces = np.array(faces, dtype=np.int64).reshape(-1, 3)
    vol = mesh.volume()
    if vol < 0:
        mesh.faces = mesh.faces[:, ::-1].copy()
        return f"orient() -> flipped {flipped} tris, inverted shell (volume now {abs(vol):.3f})"
    return f"orient() -> flipped {flipped} tris, {mesh.ntris} tris outward"


# ----------------------------------------------------------------- simplfy


def _plane_quadric(p0: np.ndarray, normal: np.ndarray, weight: float) -> np.ndarray:
    n = normal
    d = -float(np.dot(n, p0))
    q = np.empty(10)
    q[0] = n[0] * n[0]
    q[1] = n[0] * n[1]
    q[2] = n[0] * n[2]
    q[3] = n[0] * d
    q[4] = n[1] * n[1]
    q[5] = n[1] * n[2]
    q[6] = n[1] * d
    q[7] = n[2] * n[2]
    q[8] = n[2] * d
    q[9] = d * d
    return q * weight


def _quadric_cost(q: np.ndarray, x: np.ndarray) -> float:
    a = np.array([[q[0], q[1], q[2]],
                  [q[1], q[4], q[5]],
                  [q[2], q[5], q[7]]])
    b = np.array([q[3], q[6], q[8]])
    return float(x @ a @ x + 2.0 * b @ x + q[9])


def _best_position(q: np.ndarray, p1: np.ndarray, p2: np.ndarray) -> tuple[np.ndarray, float]:
    a = np.array([[q[0], q[1], q[2]],
                  [q[1], q[4], q[5]],
                  [q[2], q[5], q[7]]])
    b = np.array([q[3], q[6], q[8]])
    candidates: list[np.ndarray] = []
    try:
        if abs(np.linalg.det(a)) > 1e-12:
            candidates.append(np.linalg.solve(a, -b))
    except np.linalg.LinAlgError:
        pass
    candidates.append((p1 + p2) * 0.5)
    candidates.append(p1.copy())
    candidates.append(p2.copy())
    best_x, best_c = None, math.inf
    for x in candidates:
        c = _quadric_cost(q, x)
        if c < best_c:
            best_x, best_c = x, c
    return best_x, best_c


def simplify(mesh: Mesh, ratio: float = 0.25) -> str:
    """Quadric-error-metric edge collapse down to `ratio` of the original
    triangle count. Preserves boundaries and refuses flips."""
    ratio = float(ratio)
    if not (0.0 < ratio <= 1.0):
        raise ValueError("simplify ratio must be in (0, 1], e.g. simplify(0.25)")
    target = max(4, int(round(mesh.ntris * ratio)))
    if mesh.ntris <= target:
        return f"simplify({ratio:g}) -> already at {mesh.ntris} tris, nothing to do"

    verts = [np.array(p, dtype=np.float64) for p in mesh.verts]
    faces: list[list[int] | None] = [list(map(int, f)) for f in mesh.faces]
    nv = len(verts)

    # --- accumulate quadrics
    quad = [np.zeros(10) for _ in range(nv)]
    boundary_edges: dict[tuple[int, int], list[int]] = {}
    for f in faces:
        a, b, c = f
        pa, pb, pc = verts[a], verts[b], verts[c]
        n = np.cross(pb - pa, pc - pa)
        area = float(np.linalg.norm(n)) * 0.5
        if area <= 0.0:
            continue
        n = n / (area * 2.0)
        q = _plane_quadric(pa, n, area)
        quad[a] += q
        quad[b] += q
        quad[c] += q
    edge_faces: dict[tuple[int, int], int] = {}
    for f in faces:
        a, b, c = f
        for u, v in ((a, b), (b, c), (c, a)):
            edge_faces[(min(u, v), max(u, v))] = edge_faces.get((min(u, v), max(u, v)), 0) + 1
    for (u, v), count in edge_faces.items():
        if count == 1:  # boundary edge -> pin it with a strong perpendicular plane
            e = verts[v] - verts[u]
            n = np.cross(e, np.array([1.0, 0.0, 0.0]))
            if np.linalg.norm(n) < 1e-8:
                n = np.cross(e, np.array([0.0, 1.0, 0.0]))
            n /= np.linalg.norm(n)
            q = _plane_quadric(verts[u], n, 1000.0 * float(np.dot(e, e)))
            quad[u] += q
            quad[v] += q

    face_of_vertex: dict[int, set[int]] = {i: set() for i in range(nv)}
    for fid, f in enumerate(faces):
        for v in f:
            face_of_vertex[v].add(fid)
    adj: dict[int, set[int]] = {i: set() for i in range(nv)}
    for f in faces:
        a, b, c = f
        adj[a].update((b, c))
        adj[b].update((a, c))
        adj[c].update((a, b))

    version = [0] * nv
    heap: list[tuple[float, int, int, int, int, np.ndarray]] = []

    def push_edge(u: int, v: int) -> None:
        if u == v:
            return
        q = quad[u] + quad[v]
        x, cost = _best_position(q, verts[u], verts[v])
        heapq.heappush(heap, (cost, u, v, version[u], version[v], x))

    for (u, v) in edge_faces:
        push_edge(u, v)

    live_faces = sum(1 for f in faces if f is not None)
    collapses = 0
    rejected = 0

    def face_normal(f: list[int]) -> np.ndarray:
        pa, pb, pc = verts[f[0]], verts[f[1]], verts[f[2]]
        n = np.cross(pb - pa, pc - pa)
        ln = np.linalg.norm(n)
        return n / ln if ln > 0 else np.zeros(3)

    while heap and live_faces > target:
        cost, u, v, vu, vv, x = heapq.heappop(heap)
        if version[u] != vu or version[v] != vv:
            continue
        if not face_of_vertex[u] or not face_of_vertex[v]:
            continue
        if v not in adj[u]:
            continue
        # link condition: keeps the surface manifold
        if len(adj[u] & adj[v]) > 2:
            rejected += 1
            continue
        # refuse collapses that invert geometry
        old_pos_u, old_pos_v = verts[u], verts[v]
        bad = False
        affected = list(face_of_vertex[u])
        for fid in affected:
            f = faces[fid]
            if f is None:
                continue
            if v in f:
                continue  # will collapse to a degenerate face and be removed
            before = face_normal(f)
            verts[u] = x
            after = face_normal(f)
            verts[u] = old_pos_u
            if float(np.dot(before, after)) < 0.2:
                bad = True
                break
        if bad:
            rejected += 1
            continue

        # --- perform the collapse u -> v
        neighbours = set(adj[u]) | set(adj[v])
        for fid in affected:
            f = faces[fid]
            if f is None or u not in f:
                continue
            nf = [v if w == u else w for w in f]
            if len(set(nf)) < 3:                      # face collapsed to a sliver
                faces[fid] = None
                live_faces -= 1
                for w in set(f):
                    face_of_vertex[w].discard(fid)
                continue
            faces[fid] = nf
            face_of_vertex[u].discard(fid)
            face_of_vertex[v].add(fid)

        verts[v] = x
        quad[v] = quad[v] + quad[u]
        version[u] = -1
        version[v] += 1
        face_of_vertex[u] = set()
        adj[u] = set()

        # rebuild the one-ring adjacency around the surviving vertex
        for w in neighbours | {v}:
            if w == u:
                continue
            nb: set[int] = set()
            for fid in face_of_vertex[w]:
                f = faces[fid]
                if f is not None:
                    nb.update(f)
            nb.discard(w)
            adj[w] = nb
        for w in adj[v]:
            adj[w].add(v)
            push_edge(v, w)
        collapses += 1

    # --- compact
    keep_faces = [f for f in faces if f is not None]
    used = sorted({i for f in keep_faces for i in f})
    remap = {old: new for new, old in enumerate(used)}
    mesh.verts = np.array([verts[i] for i in used], dtype=np.float64).reshape(-1, 3)
    mesh.faces = np.array([[remap[i] for i in f] for f in keep_faces], dtype=np.int64).reshape(-1, 3)
    return (f"simplify({ratio:g}) -> {len(keep_faces)} tris "
            f"({collapses} collapses, {rejected} rejected)")


# ------------------------------------------------------------------- others


def crease(mesh: Mesh, degrees: float = 40.0) -> str:
    """Set the shading crease angle: edges sharper than this shade flat."""
    deg = float(degrees)
    if not (0.0 <= deg <= 180.0):
        raise ValueError("smooth() takes an angle between 0 and 180 degrees")
    mesh.crease = deg
    return f"smooth({deg:g}) -> crease angle {deg:g}deg"


def quantize(mesh: Mesh, bits: int = 16) -> str:
    """Snap positions to a uniform integer grid (the format GPU vertex buffers
    actually store) and merge anything that lands in the same cell."""
    bits = int(bits)
    if not (4 <= bits <= 24):
        raise ValueError("quantize() takes between 4 and 24 bits")
    levels = (1 << bits) - 1
    lo, hi = mesh.bounds()
    extent = np.maximum(hi - lo, 1e-9)
    grid_pos = np.round((mesh.verts - lo) / extent * levels)
    mesh.verts = grid_pos / levels * extent + lo
    before = mesh.nverts
    weld(mesh, eps=float(np.max(extent)) / levels * 0.5)
    return (f"quantize({bits}) -> {mesh.nverts} verts "
            f"({before - mesh.nverts} merged), indices fit in {2 if bits <= 16 else 4} bytes")


def center(mesh: Mesh) -> str:
    lo, hi = mesh.bounds()
    c = (lo + hi) * 0.5
    mesh.verts = mesh.verts - c
    extent = float(np.max(hi - lo))
    if extent > 0:
        mesh.verts = mesh.verts * (2.0 / extent)
    return f"center() -> centred, longest edge = 2.0"


def move(mesh: Mesh, dx: float = 0.0, dy: float = 0.0, dz: float = 0.0) -> str:
    """Bake a translation into the vertices."""
    mesh.verts = mesh.verts + np.array([dx, dy, dz], dtype=np.float64)[None, :]
    return f"move({dx:g}, {dy:g}, {dz:g}) -> baked into {mesh.nverts} verts"


def rotate(mesh: Mesh, axis: str = "y", degrees: float = 0.0) -> str:
    """Bake a rotation into the vertices."""
    mesh.rotated(axis, float(degrees))
    return f"rotate({axis}, {degrees:g}) -> baked into {mesh.nverts} verts"


def flip(mesh: Mesh) -> str:
    mesh.faces = mesh.faces[:, ::-1].copy()
    return "flip() -> winding reversed"


def mirror(mesh: Mesh, axis: str = "x") -> str:
    if axis not in ("x", "y", "z"):
        raise ValueError("mirror() takes an axis: x, y or z")
    k = "xyz".index(axis)
    mesh.verts[:, k] *= -1.0
    mesh.faces = mesh.faces[:, ::-1].copy()
    return f"mirror({axis}) -> mirrored across {axis}"


PASSES: dict[str, Callable[..., str]] = {
    "weld": weld,
    "dedupe": dedupe,
    "orient": orient,
    "simplify": simplify,
    "smooth": crease,
    "crease": crease,
    "quantize": quantize,
    "center": center,
    "flip": flip,
    "mirror": mirror,
    "move": move,
    "rotate": rotate,
}

PASS_HELP = {
    "weld(eps)": "merge vertices closer than eps (default 1e-4)",
    "dedupe()": "remove duplicate and degenerate triangles",
    "orient()": "make winding consistent and outward-facing",
    "simplify(ratio)": "quadric error metric decimation to ratio of tris",
    "smooth(deg)": "set the shading crease angle (default 40)",
    "quantize(bits)": "snap positions to a bits-wide integer grid",
    "center()": "recentre the mesh and normalise its size",
    "flip()": "reverse triangle winding",
    "mirror(axis)": "mirror across an axis (x, y or z)",
    "move(dx, dy, dz)": "bake a translation into the geometry",
    "rotate(axis, deg)": "bake a rotation into the geometry",
}


def run_pass(mesh: Mesh, name: str, args: list) -> str:
    fn = PASSES.get(name)
    if fn is None:
        raise KeyError(f"unknown optimization pass {name!r}. available: {', '.join(PASSES)}")
    return fn(mesh, *args)
