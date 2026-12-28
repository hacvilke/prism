"""The PRISM interpreter: walks the AST, builds meshes, runs optimization
pipelines and hands scenes to the rasteriser."""

from __future__ import annotations

import math
import os
import sys
import time
from dataclasses import dataclass, field

import numpy as np

from . import mesh as meshmod
from . import optimize as opt
from .parser import (
    Binary, Call, Camera, Canvas, ColorLit, Expr, Let, MaterialDecl, MeshDecl, Num,
    Optimize, Place, PointLight, Print, Program, Render, Stats, Str, Sun, Unary, Var, VecLit,
)
from .render import Material, PointLight as ScenePointLight, Scene, SceneObject, SunLight, render_to_file


class PrismRuntimeError(Exception):
    def __init__(self, message: str, line: int = 0, file: str = ""):
        loc = f"{file}:{line}: " if line else ""
        super().__init__(f"{loc}{message}")


DEFAULT_PALETTE = [
    (0.20, 0.72, 0.60),
    (0.95, 0.62, 0.28),
    (0.36, 0.60, 0.92),
    (0.90, 0.38, 0.45),
    (0.66, 0.52, 0.92),
    (0.88, 0.84, 0.42),
]


def parse_color(value) -> tuple[float, float, float]:
    if isinstance(value, tuple) and len(value) == 3:
        return tuple(float(min(max(c, 0.0), 1.0)) for c in value)  # type: ignore[return-value]
    raise PrismRuntimeError(f"expected a colour, got {format_value(value)}")


def format_value(v) -> str:
    if isinstance(v, float):
        return f"{v:g}"
    if isinstance(v, tuple):
        if all(isinstance(c, float) and 0.0 <= c <= 1.0 for c in v) and len(v) == 3:
            return "(" + ", ".join(f"{c:.3g}" for c in v) + ")"
        return "(" + ", ".join(f"{c:g}" for c in v) + ")"
    if isinstance(v, meshmod.Mesh):
        return f"<mesh {v.name}: {v.nverts}v/{v.ntris}t>"
    return str(v)


# --------------------------------------------------------------- builtin fns


def _kw(kwargs: dict, name: str, default):
    return kwargs.get(name, default)


def _require_number(v, what: str) -> float:
    if not isinstance(v, float):
        raise PrismRuntimeError(f"{what} must be a number, got {format_value(v)}")
    return v


BUILTINS = {
    "sphere": lambda a, k, base: meshmod.sphere(
        radius=_kw(k, "radius", a[0] if a else 1.0),
        segs=int(_kw(k, "segs", k.get("segments", 24))),
        rings=int(_kw(k, "rings", 12))),
    "box": lambda a, k, base: meshmod.box(size=_kw(k, "size", a[0] if a else 1.0)),
    "cube": lambda a, k, base: meshmod.box(size=_kw(k, "size", a[0] if a else 1.0)),
    "torus": lambda a, k, base: meshmod.torus(
        major=_kw(k, "major", a[0] if a else 1.0),
        minor=_kw(k, "minor", a[1] if len(a) > 1 else 0.35),
        segs=int(_kw(k, "segs", a[2] if len(a) > 2 else 32)),
        rings=int(_kw(k, "rings", a[3] if len(a) > 3 else 16))),
    "plane": lambda a, k, base: meshmod.plane(
        size=_kw(k, "size", a[0] if a else 2.0),
        segs=int(_kw(k, "segs", a[1] if len(a) > 1 else 1))),
    "cylinder": lambda a, k, base: meshmod.cylinder(
        radius=_kw(k, "radius", a[0] if a else 0.5),
        height=_kw(k, "height", a[1] if len(a) > 1 else 1.0),
        segs=int(_kw(k, "segs", a[2] if len(a) > 2 else 24))),
    "cone": lambda a, k, base: meshmod.cone(
        radius=_kw(k, "radius", a[0] if a else 0.6),
        height=_kw(k, "height", a[1] if len(a) > 1 else 1.2),
        segs=int(_kw(k, "segs", a[2] if len(a) > 2 else 24))),
    "obj": lambda a, k, base: meshmod.load_obj(
        str(_kw(k, "path", a[0] if a else "")), base_dir=base),
    "copy": lambda a, k, base: (a[0] if a else k["m"]).clone(),
    "merge": lambda a, k, base: meshmod.merge(
        a[0] if len(a) > 0 else k["a"], a[1] if len(a) > 1 else k["b"]),
    "sin": lambda a, k, base: math.sin(_require_number(a[0], "sin()")),
    "cos": lambda a, k, base: math.cos(_require_number(a[0], "cos()")),
    "tan": lambda a, k, base: math.tan(_require_number(a[0], "tan()")),
    "sqrt": lambda a, k, base: math.sqrt(max(0.0, _require_number(a[0], "sqrt()"))),
    "abs": lambda a, k, base: abs(_require_number(a[0], "abs()")),
    "min": lambda a, k, base: float(min(_require_number(x, "min()") for x in a)),
    "max": lambda a, k, base: float(max(_require_number(x, "max()") for x in a)),
    "clamp": lambda a, k, base: float(min(max(_require_number(a[0], "clamp()"), a[1]), a[2]))
    if len(a) == 3 else 0.0,
    "radians": lambda a, k, base: math.radians(_require_number(a[0], "radians()")),
    "degrees": lambda a, k, base: math.degrees(_require_number(a[0], "degrees()")),
    "vec": lambda a, k, base: tuple(_require_number(x, "vec()") for x in a[:3]),
}


# ------------------------------------------------------------------ runtime


@dataclass
class MeshEntry:
    mesh: meshmod.Mesh
    original_verts: int
    original_tris: int
    log: list[str] = field(default_factory=list)

    @property
    def tri_reduction(self) -> float:
        if self.original_tris == 0:
            return 0.0
        return 1.0 - self.mesh.ntris / self.original_tris


class Runtime:
    def __init__(self, program: Program, base_dir: str = ".", echo: bool = True,
                 out=sys.stdout):
        self.program = program
        self.base_dir = base_dir
        self.echo = echo
        self.out = out
        self.env: dict[str, object] = {}
        self.meshes: dict[str, MeshEntry] = {}
        self.materials: dict[str, Material] = {}
        self.scene = Scene()
        # three-point lighting: warm key, cool fill, warm rim
        self.scene.suns = [
            SunLight(direction=(-0.55, -1.0, -0.5), color=(1.0, 0.95, 0.87), intensity=0.85),
            SunLight(direction=(0.9, -0.15, 0.35), color=(0.45, 0.60, 0.95), intensity=0.25),
            SunLight(direction=(0.1, 0.45, 0.9), color=(1.0, 0.72, 0.50), intensity=0.35),
        ]
        self.renders: list[dict] = []
        self.placements = 0
        self._auto_material = 0
        self._default_lights = True

    # -- output ------------------------------------------------------------
    def say(self, text: str) -> None:
        if self.echo:
            print(text, file=self.out)

    # -- helpers -----------------------------------------------------------
    def fail(self, message: str, line: int = 0):
        raise PrismRuntimeError(message, line, self.program.source_name)

    def lookup_mesh(self, name: str, line: int) -> MeshEntry:
        entry = self.meshes.get(name)
        if entry is None:
            known = ", ".join(self.meshes) or "none declared"
            self.fail(f"unknown mesh {name!r} (known meshes: {known})", line)
        return entry

    def material_for(self, name: str | None, line: int) -> Material:
        if name is None:
            pal = DEFAULT_PALETTE[self._auto_material % len(DEFAULT_PALETTE)]
            self._auto_material += 1
            return Material(color=pal)
        mat = self.materials.get(name)
        if mat is None:
            known = ", ".join(self.materials) or "none declared"
            self.fail(f"unknown material {name!r} (known materials: {known})", line)
        return Material(color=mat.color, spec=mat.spec, shine=mat.shine, emissive=mat.emissive)

    # -- expressions -------------------------------------------------------
    def eval(self, expr: Expr):
        if isinstance(expr, Num):
            return float(expr.value)
        if isinstance(expr, Str):
            return expr.value
        if isinstance(expr, ColorLit):
            h = expr.hex.lstrip("#")
            return (int(h[0:2], 16) / 255.0, int(h[2:4], 16) / 255.0, int(h[4:6], 16) / 255.0)
        if isinstance(expr, VecLit):
            return tuple(self.eval(c) for c in expr.comps)
        if isinstance(expr, Var):
            if expr.name in self.env:
                return self.env[expr.name]
            self.fail(f"undefined name {expr.name!r}", expr.line)
        if isinstance(expr, Unary):
            v = self.eval(expr.operand)
            return _neg(v)
        if isinstance(expr, Binary):
            left = self.eval(expr.left)
            right = self.eval(expr.right)
            return _arith(expr.op, left, right, expr.line, self)
        if isinstance(expr, Call):
            return self.call(expr)
        self.fail(f"cannot evaluate expression {expr!r}", getattr(expr, "line", 0))

    def call(self, expr: Call):
        fn = BUILTINS.get(expr.name)
        if fn is None:
            self.fail(f"unknown function {expr.name}()", expr.line)
        args = [self.eval(a) for a in expr.args]
        kwargs = {k: self.eval(v) for k, v in expr.kwargs.items()}
        try:
            value = fn(args, kwargs, self.base_dir)
        except FileNotFoundError as exc:
            self.fail(str(exc), expr.line)
        except (TypeError, ValueError) as exc:
            self.fail(f"{expr.name}(): {exc}", expr.line)
        return value

    # -- statements --------------------------------------------------------
    def run(self) -> dict:
        for stmt in self.program.statements:
            self.exec(stmt)
        self.say("")
        self.say(self.summary_table())
        return {"meshes": self.meshes, "renders": self.renders, "scene": self.scene}

    def exec(self, stmt) -> None:
        if isinstance(stmt, Canvas):
            w = self.eval(stmt.width)
            h = self.eval(stmt.height)
            if w <= 0 or h <= 0:
                self.fail("canvas size must be positive", stmt.line)
            self.scene.width, self.scene.height = int(w), int(h)
            if stmt.aa is not None:
                self.scene.aa = max(1, min(4, int(self.eval(stmt.aa))))
            if stmt.bg is not None:
                self.scene.bg = parse_color(self.eval(stmt.bg))
            return

        if isinstance(stmt, Camera):
            if stmt.at is not None:
                self.scene.eye = tuple(self.eval(stmt.at))
            if stmt.look is not None:
                self.scene.look = tuple(self.eval(stmt.look))
            if stmt.up is not None:
                self.scene.up = tuple(self.eval(stmt.up))
            if stmt.fov is not None:
                self.scene.fov = float(self.eval(stmt.fov))
            return

        if isinstance(stmt, Sun):
            direction = tuple(self.eval(stmt.direction)) if stmt.direction is not None else (-0.4, -1.0, -0.5)
            color = parse_color(self.eval(stmt.color)) if stmt.color is not None else (1.0, 0.97, 0.92)
            intensity = float(self.eval(stmt.intensity)) if stmt.intensity is not None else 1.0
            if self._default_lights:
                self.scene.suns = []
                self._default_lights = False
            self.scene.suns.append(SunLight(direction=direction, color=color, intensity=intensity,
                                            shadow=(None if stmt.shadow is None else bool(stmt.shadow))))
            return

        if isinstance(stmt, PointLight):
            at = tuple(self.eval(stmt.at)) if stmt.at is not None else (2.0, 2.0, 2.0)
            color = parse_color(self.eval(stmt.color)) if stmt.color is not None else (0.6, 0.75, 1.0)
            power = float(self.eval(stmt.power)) if stmt.power is not None else 4.0
            if self._default_lights:
                self.scene.suns = []
                self._default_lights = False
            self.scene.points.append(ScenePointLight(at=at, color=color, power=power))
            return

        if isinstance(stmt, MaterialDecl):
            color = parse_color(self.eval(stmt.color)) if stmt.color is not None else (0.72, 0.74, 0.78)
            spec = float(self.eval(stmt.spec)) if stmt.spec is not None else 0.35
            shine = float(self.eval(stmt.shine)) if stmt.shine is not None else 24.0
            emissive = float(self.eval(stmt.emissive)) if stmt.emissive is not None else 0.0
            self.materials[stmt.name] = Material(color=color, spec=spec, shine=shine, emissive=emissive)
            self.say(f"material {stmt.name}: #{_hex(color)} spec={spec:g} shine={shine:g}"
                     + (f" emissive={emissive:g}" if emissive else ""))
            return

        if isinstance(stmt, Let):
            self.env[stmt.name] = self.eval(stmt.expr)
            return

        if isinstance(stmt, MeshDecl):
            value = self.eval(stmt.expr)
            if not isinstance(value, meshmod.Mesh):
                self.fail(f"mesh {stmt.name!r} must be built from a mesh expression "
                          f"like sphere(), not {format_value(value)}", stmt.line)
            value.name = stmt.name
            entry = MeshEntry(mesh=value, original_verts=value.nverts, original_tris=value.ntris)
            self.meshes[stmt.name] = entry
            self.env[stmt.name] = value
            self.say(f"mesh {stmt.name}: {value.nverts} verts, {value.ntris} tris")
            return

        if isinstance(stmt, Optimize):
            entry = self.lookup_mesh(stmt.target, stmt.line)
            for p in stmt.passes:
                args = []
                for a in p.args:
                    # a bare axis word (mirror(x)) is an axis name, not a variable
                    if isinstance(a, Var) and a.name in ("x", "y", "z"):
                        args.append(a.name)
                    else:
                        args.append(self.eval(a))
                clean = []
                for a in args:
                    clean.append(int(a) if isinstance(a, float) and a.is_integer() and p.name in
                                 ("quantize",) else a)
                try:
                    report = opt.run_pass(entry.mesh, p.name, clean)
                except KeyError as exc:
                    self.fail(str(exc).strip("'\""), p.line)
                except (TypeError, ValueError) as exc:
                    self.fail(f"{p.name}(): {exc}", p.line)
                entry.log.append(report)
                self.say(f"  optimize {stmt.target}: {report}")
            return

        if isinstance(stmt, Place):
            entry = self.lookup_mesh(stmt.mesh, stmt.line)
            clone = entry.mesh.clone()
            if stmt.scale is not None:
                clone.scaled(self.eval(stmt.scale))
            for axis, deg in stmt.rots:
                if axis not in ("x", "y", "z"):
                    self.fail(f"rot axis must be x, y or z, got {axis!r}", stmt.line)
                clone.rotated(axis, float(self.eval(deg)))
            if stmt.at is not None:
                clone.translated(self.eval(stmt.at))
            mat = self.material_for(stmt.material, stmt.line)
            self.scene.objects.append(SceneObject(mesh=clone, material=mat, name=stmt.mesh))
            self.placements += 1
            self.say(f"place {stmt.mesh} -> object #{self.placements} ({clone.ntris} tris)")
            return

        if isinstance(stmt, Render):
            if not self.scene.objects:
                self.fail("nothing to render: use `place <mesh>` first", stmt.line)
            self._resolve_shadows()
            path = stmt.path
            parent = os.path.dirname(os.path.abspath(path))
            os.makedirs(parent, exist_ok=True)
            info = render_to_file(self.scene, path)
            self.renders.append(info)
            self.say(f"render -> {path}  {info['resolution'][0]}x{info['resolution'][1]}"
                     f"  {info['rasterized']} tri-draws  {info['seconds']:.2f}s")
            return

        if isinstance(stmt, Stats):
            if stmt.target:
                self.say(self.mesh_table(self.lookup_mesh(stmt.target, stmt.line)))
            else:
                self.say(self.summary_table())
            return

        if isinstance(stmt, Print):
            value = self.eval(stmt.expr)
            self.say(format_value(value))
            return

        self.fail(f"unhandled statement {type(stmt).__name__}", getattr(stmt, "line", 0))

    g = None

    def _resolve_shadows(self) -> None:
        """Only the brightest sun casts a shadow map unless the program says
        otherwise with the `shadow` / `noshadow` flags."""
        suns = self.scene.suns
        if not suns:
            return
        explicit = [s for s in suns if s.shadow is True]
        if explicit:
            for s in suns:
                s.shadow = s.shadow is True
            return
        best = max(range(len(suns)), key=lambda i: suns[i].intensity)
        for i, s in enumerate(suns):
            s.shadow = (i == best)

    _default_lights = True

    # -- reporting ---------------------------------------------------------
    def mesh_table(self, entry: MeshEntry) -> str:
        m = entry.mesh
        red = entry.tri_reduction * 100.0
        lines = [f"{m.name}: {m.nverts} verts / {m.ntris} tris "
                 f"({entry.original_tris} before, -{red:.0f}% tris, {_bytes(m.memory_bytes())})"]
        for item in entry.log:
            lines.append(f"    {item}")
        return "\n".join(lines)

    def summary_table(self) -> str:
        if not self.meshes:
            return "no meshes"
        rows = []
        head = f"{'mesh':<14}{'verts':>8}{'tris':>8}{'was':>8}{'saved':>8}{'GPU':>10}"
        rows.append(head)
        rows.append("-" * len(head))
        for name, entry in self.meshes.items():
            m = entry.mesh
            rows.append(f"{name:<14}{m.nverts:>8}{m.ntris:>8}{entry.original_tris:>8}"
                        f"{entry.tri_reduction * 100:>7.0f}%{_bytes(m.memory_bytes()):>10}")
        if self.renders:
            rows.append("")
            for info in self.renders:
                rows.append(f"render {info['path']}: {info['resolution'][0]}x{info['resolution'][1]}"
                            f" @{info['samples']}x samples, {info['seconds']:.2f}s")
        rows.append(f"placements: {self.placements}, objects in scene: {len(self.scene.objects)}")
        return "\n".join(rows)


def _neg(v):
    if isinstance(v, tuple):
        return tuple(-c for c in v)
    if isinstance(v, float):
        return -v
    raise PrismRuntimeError(f"cannot negate {format_value(v)}")


def _arith(op: str, a, b, line: int, rt: Runtime):
    if isinstance(a, meshmod.Mesh) or isinstance(b, meshmod.Mesh):
        rt.fail("arithmetic on meshes is not supported; use merge(a, b)", line)
    if isinstance(a, tuple) or isinstance(b, tuple):
        av = a if isinstance(a, tuple) else (a, a, a)
        bv = b if isinstance(b, tuple) else (b, b, b)
        if len(av) != len(bv):
            rt.fail("vector sizes do not match", line)
        if op == "+":
            return tuple(x + y for x, y in zip(av, bv))
        if op == "-":
            return tuple(x - y for x, y in zip(av, bv))
        if op == "*":
            return tuple(x * y for x, y in zip(av, bv))
        if op == "/":
            return tuple(x / y for x, y in zip(av, bv))
        rt.fail(f"operator {op!r} is not defined for vectors", line)
    if isinstance(a, float) and isinstance(b, float):
        if op == "+":
            return a + b
        if op == "-":
            return a - b
        if op == "*":
            return a * b
        if op == "/":
            if b == 0:
                rt.fail("division by zero", line)
            return a / b
        if op == "%":
            return math.fmod(a, b)
    rt.fail(f"cannot apply {op!r} to {format_value(a)} and {format_value(b)}", line)


def _hex(color) -> str:
    return "".join(f"{int(round(max(0.0, min(1.0, c)) * 255)):02x}" for c in color)


def _bytes(n: int) -> str:
    if n < 1024:
        return f"{n} B"
    if n < 1024 * 1024:
        return f"{n / 1024:.1f} kB"
    return f"{n / (1024 * 1024):.2f} MB"


def run_source(source: str, source_name: str = "<source>", base_dir: str = ".",
               echo: bool = True, out=sys.stdout) -> dict:
    from .parser import parse
    program = parse(source, source_name)
    rt = Runtime(program, base_dir=base_dir, echo=echo, out=out)
    return rt.run()
