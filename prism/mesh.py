"""Mesh primitives, the Mesh container, and an OBJ loader."""

from __future__ import annotations

import math
import os
from dataclasses import dataclass, field
from typing import Iterable

import numpy as np


@dataclass
class Mesh:
    verts: np.ndarray                 # (N, 3) float64
    faces: np.ndarray                 # (M, 3) int32
    name: str = "mesh"
    history: list[str] = field(default_factory=list)
    crease: float = 40.0            # shading crease angle in degrees

    def __post_init__(self):
        self.verts = np.asarray(self.verts, dtype=np.float64).reshape(-1, 3)
        self.faces = np.asarray(self.faces, dtype=np.int64).reshape(-1, 3)

    # -- basics ------------------------------------------------------------
    def clone(self, name: str | None = None) -> "Mesh":
        return Mesh(self.verts.copy(), self.faces.copy(),
                    name or self.name, list(self.history), self.crease)

    @property
    def nverts(self) -> int:
        return int(self.verts.shape[0])

    @property
    def ntris(self) -> int:
        return int(self.faces.shape[0])

    def edges(self) -> set[tuple[int, int]]:
        out: set[tuple[int, int]] = set()
        for a, b, c in self.faces:
            for u, v in ((a, b), (b, c), (c, a)):
                out.add((int(u), int(v)) if u < v else (int(v), int(u)))
        return out

    def nedges(self) -> int:
        return len(self.edges())

    def bounds(self) -> tuple[np.ndarray, np.ndarray]:
        if self.nverts == 0:
            return np.zeros(3), np.zeros(3)
        return self.verts.min(axis=0), self.verts.max(axis=0)

    def surface_area(self) -> float:
        v, f = self.verts, self.faces
        if len(f) == 0:
            return 0.0
        a, b, c = v[f[:, 0]], v[f[:, 1]], v[f[:, 2]]
        return float(np.linalg.norm(np.cross(b - a, c - a), axis=1).sum() * 0.5)

    def volume(self) -> float:
        v, f = self.verts, self.faces
        if len(f) == 0:
            return 0.0
        a, b, c = v[f[:, 0]], v[f[:, 1]], v[f[:, 2]]
        return float(np.einsum("ij,ij->i", a, np.cross(b, c)).sum() / 6.0)

    def memory_bytes(self) -> int:
        """Rough GPU-ready footprint: 12 B positions + 12 B normals per vertex,
        12 B indices per triangle, assuming a 32-bit index buffer."""
        return self.nverts * 24 + self.ntris * 12

    def report(self) -> dict:
        return {
            "name": self.name,
            "vertices": self.nverts,
            "triangles": self.ntris,
            "edges": self.nedges(),
            "euler": self.nverts - self.nedges() + self.ntris,
            "area": self.surface_area(),
            "volume": self.volume(),
            "bytes": self.memory_bytes(),
        }

    # -- transforms --------------------------------------------------------
    def transform(self, matrix: np.ndarray) -> "Mesh":
        self.verts = self.verts @ matrix.T
        return self

    def translated(self, offset: Iterable[float]) -> "Mesh":
        self.verts = self.verts + np.asarray(list(offset), dtype=np.float64)[None, :]
        return self

    def scaled(self, s: float | Iterable[float]) -> "Mesh":
        s = np.asarray(s, dtype=np.float64)
        if s.ndim == 0:
            s = np.array([s, s, s])
        self.verts = self.verts * s[None, :]
        return self

    def rotated(self, axis: str, degrees: float) -> "Mesh":
        a = math.radians(degrees)
        c, s = math.cos(a), math.sin(a)
        if axis == "x":
            m = np.array([[1, 0, 0], [0, c, -s], [0, s, c]], dtype=np.float64)
        elif axis == "y":
            m = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]], dtype=np.float64)
        elif axis == "z":
            m = np.array([[c, -s, 0], [s, c, 0], [0, 0, 1]], dtype=np.float64)
        else:
            raise ValueError(f"unknown axis {axis!r}, use x, y or z")
        return self.transform(m)

    def normalized_to_unit(self) -> "Mesh":
        """Center at origin and scale so the largest extent is 2 (radius 1)."""
        lo, hi = self.bounds()
        center = (lo + hi) * 0.5
        extent = float(np.max(hi - lo)) or 1.0
        self.verts = (self.verts - center) * (2.0 / extent)
        return self

    # -- derived geometry --------------------------------------------------
    def face_normals(self) -> np.ndarray:
        v, f = self.verts, self.faces
        a, b, c = v[f[:, 0]], v[f[:, 1]], v[f[:, 2]]
        n = np.cross(b - a, c - a)
        length = np.linalg.norm(n, axis=1)
        length[length == 0] = 1.0
        return n / length[:, None]

    def vertex_normals(self, crease_deg: float = 40.0) -> tuple[np.ndarray, np.ndarray]:
        """Returns (smooth vertex normals, per-face flat normals)."""
        v, f = self.verts, self.faces
        fn = self.face_normals()
        if len(f) == 0:
            return np.zeros((self.nverts, 3)), fn
        # area-weighted accumulation
        a, b, c = v[f[:, 0]], v[f[:, 1]], v[f[:, 2]]
        raw = np.cross(b - a, c - a)          # unnormalised => area weighted
        acc = np.zeros_like(v)
        for k in range(3):
            np.add.at(acc, f[:, k], raw)
        ln = np.linalg.norm(acc, axis=1)
        ln[ln == 0] = 1.0
        vn = acc / ln[:, None]
        return vn, fn


# ------------------------------------------------------------------ builders


def sphere(radius: float = 1.0, segs: int = 24, rings: int = 12) -> Mesh:
    segs = max(3, int(segs))
    rings = max(2, int(rings))
    verts = []
    for r in range(rings + 1):
        phi = math.pi * r / rings
        y = math.cos(phi) * radius
        rr = math.sin(phi) * radius
        for s in range(segs):
            theta = 2.0 * math.pi * s / segs
            verts.append((rr * math.cos(theta), y, rr * math.sin(theta)))
    faces = []
    for r in range(rings):
        for s in range(segs):
            a = r * segs + s
            b = r * segs + (s + 1) % segs
            c = (r + 1) * segs + s
            d = (r + 1) * segs + (s + 1) % segs
            if r != 0:
                faces.append((a, c, b))
            if r != rings - 1:
                faces.append((b, c, d))
    return Mesh(np.array(verts), np.array(faces)[:, ::-1], name="sphere")


def box(size: float = 1.0) -> Mesh:
    h = size * 0.5
    v = np.array([
        (-h, -h, -h), (h, -h, -h), (h, h, -h), (-h, h, -h),
        (-h, -h, h), (h, -h, h), (h, h, h), (-h, h, h),
    ])
    f = np.array([
        (0, 3, 2), (0, 2, 1),   # -z
        (4, 5, 6), (4, 6, 7),   # +z
        (0, 1, 5), (0, 5, 4),   # -y
        (3, 7, 6), (3, 6, 2),   # +y
        (0, 4, 7), (0, 7, 3),   # -x
        (1, 2, 6), (1, 6, 5),   # +x
    ])
    return Mesh(v, f, name="box")


def torus(major: float = 1.0, minor: float = 0.35, segs: int = 32, rings: int = 16) -> Mesh:
    segs = max(3, int(segs))
    rings = max(3, int(rings))
    verts = []
    for i in range(segs):
        u = 2.0 * math.pi * i / segs
        for j in range(rings):
            v = 2.0 * math.pi * j / rings
            x = (major + minor * math.cos(v)) * math.cos(u)
            y = minor * math.sin(v)
            z = (major + minor * math.cos(v)) * math.sin(u)
            verts.append((x, y, z))
    faces = []
    for i in range(segs):
        for j in range(rings):
            a = i * rings + j
            b = ((i + 1) % segs) * rings + j
            c = ((i + 1) % segs) * rings + (j + 1) % rings
            d = i * rings + (j + 1) % rings
            faces.append((a, b, c))
            faces.append((a, c, d))
    return Mesh(np.array(verts), np.array(faces)[:, ::-1], name="torus")


def plane(size: float = 2.0, segs: int = 1) -> Mesh:
    segs = max(1, int(segs))
    verts, faces = [], []
    for i in range(segs + 1):
        for j in range(segs + 1):
            verts.append((-size / 2 + size * j / segs, 0.0, -size / 2 + size * i / segs))
    for i in range(segs):
        for j in range(segs):
            a = i * (segs + 1) + j
            b = a + 1
            c = a + segs + 1
            d = c + 1
            faces.append((a, c, b))
            faces.append((b, c, d))
    return Mesh(np.array(verts), np.array(faces), name="plane")


def cylinder(radius: float = 0.5, height: float = 1.0, segs: int = 24) -> Mesh:
    segs = max(3, int(segs))
    h = height * 0.5
    verts = []
    for s in range(segs):
        a = 2.0 * math.pi * s / segs
        verts.append((radius * math.cos(a), -h, radius * math.sin(a)))
    for s in range(segs):
        a = 2.0 * math.pi * s / segs
        verts.append((radius * math.cos(a), h, radius * math.sin(a)))
    verts.append((0.0, -h, 0.0))
    verts.append((0.0, h, 0.0))
    cb, ct = 2 * segs, 2 * segs + 1
    faces = []
    for s in range(segs):
        s2 = (s + 1) % segs
        faces.append((s, s2, segs + s2))
        faces.append((s, segs + s2, segs + s))
        faces.append((cb, s2, s))
        faces.append((ct, segs + s, segs + s2))
    return Mesh(np.array(verts), np.array(faces)[:, ::-1], name="cylinder")


def cone(radius: float = 0.6, height: float = 1.2, segs: int = 24) -> Mesh:
    segs = max(3, int(segs))
    h = height * 0.5
    verts = [(radius * math.cos(2 * math.pi * s / segs), -h, radius * math.sin(2 * math.pi * s / segs))
             for s in range(segs)]
    apex = len(verts)
    verts.append((0.0, h, 0.0))
    center = len(verts)
    verts.append((0.0, -h, 0.0))
    faces = []
    for s in range(segs):
        s2 = (s + 1) % segs
        faces.append((s, s2, apex))
        faces.append((center, s2, s))
    return Mesh(np.array(verts), np.array(faces)[:, ::-1], name="cone")


def grid(segs: int = 8) -> Mesh:
    return plane(size=2.0, segs=segs)


def merge(a: Mesh, b: Mesh) -> Mesh:
    offset = a.nverts
    return Mesh(np.vstack([a.verts, b.verts]), np.vstack([a.faces, b.faces + offset]), name="merged")


def load_obj(path: str, base_dir: str = ".") -> Mesh:
    full = path if os.path.isabs(path) else os.path.join(base_dir, path)
    if not os.path.exists(full):
        raise FileNotFoundError(f"cannot read mesh file {path!r} (looked in {os.path.abspath(full)})")
    verts: list[tuple[float, float, float]] = []
    faces: list[tuple[int, int, int]] = []
    with open(full, "r", encoding="utf-8", errors="replace") as fh:
        for line in fh:
            parts = line.split()
            if not parts:
                continue
            tag = parts[0]
            if tag == "v" and len(parts) >= 4:
                verts.append((float(parts[1]), float(parts[2]), float(parts[3])))
            elif tag == "f" and len(parts) >= 4:
                idx = []
                for chunk in parts[1:]:
                    raw = chunk.split("/")[0]
                    if raw == "":
                        continue
                    i = int(raw)
                    idx.append(i - 1 if i > 0 else len(verts) + i)
                for k in range(1, len(idx) - 1):
                    faces.append((idx[0], idx[k], idx[k + 1]))
    if not faces:
        raise ValueError(f"{path!r} contains no faces")
    m = Mesh(np.array(verts, dtype=np.float64), np.array(faces, dtype=np.int64),
             name=os.path.splitext(os.path.basename(full))[0])
    return m


def save_obj(mesh: Mesh, path: str) -> None:
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(f"# written by PRISM\n# {mesh.name}: {mesh.nverts} verts / {mesh.ntris} tris\n")
        for x, y, z in mesh.verts:
            fh.write(f"v {x:.6f} {y:.6f} {z:.6f}\n")
        for a, b, c in mesh.faces:
            fh.write(f"f {int(a) + 1} {int(b) + 1} {int(c) + 1}\n")
