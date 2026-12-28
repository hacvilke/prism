"""PRISM test suite.  Run with:  python3 -m unittest discover -s tests -v"""

from __future__ import annotations

import io
import os
import struct
import sys
import tempfile
import unittest

try:
    import numpy as np
except ImportError:                                       # pragma: no cover
    raise unittest.SkipTest("the Python reference needs numpy (pip install numpy)")

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from prism import optimize as opt                      # noqa: E402
from prism.lexer import PrismSyntaxError, tokenize     # noqa: E402
from prism.mesh import Mesh, box, load_obj, plane, sphere, torus   # noqa: E402
from prism.parser import Call, Optimize, Place, parse  # noqa: E402
from prism.render import (Material, Scene, SceneObject, SunLight,  # noqa: E402
                          _build_shadow_map, render_scene)
from prism.runtime import PrismRuntimeError, run_source  # noqa: E402


def valence(mesh: Mesh) -> dict[int, int]:
    counts: dict[tuple[int, int], int] = {}
    for a, b, c in mesh.faces:
        for u, v in ((a, b), (b, c), (c, a)):
            key = (min(u, v), max(u, v))
            counts[key] = counts.get(key, 0) + 1
    hist: dict[int, int] = {}
    for n in counts.values():
        hist[n] = hist.get(n, 0) + 1
    return hist


class TestLexer(unittest.TestCase):
    def test_colour_literal_versus_comment(self):
        toks = tokenize('material a color #12ab34 # this is a comment\n')
        kinds = [t.kind for t in toks]
        self.assertEqual(kinds.count("COLOR"), 1)
        self.assertEqual([t.value for t in toks if t.kind == "COLOR"], ["#12ab34"])

    def test_short_hash_is_a_comment(self):
        toks = tokenize("#fff is not a colour, it is a comment\n")
        self.assertNotIn("COLOR", [t.kind for t in toks])

    def test_unterminated_string_is_reported(self):
        with self.assertRaises(PrismSyntaxError) as ctx:
            tokenize('mesh a = "no closing quote\n')
        self.assertIn("unterminated", str(ctx.exception))
        self.assertEqual(ctx.exception.line, 1)

    def test_numbers(self):
        toks = [t.value for t in tokenize("1 2.5 3e-4 .5\n") if t.kind == "NUMBER"]
        self.assertEqual(toks, [1.0, 2.5, 0.0003, 0.5])


class TestParser(unittest.TestCase):
    def test_multiline_optimize_pipeline(self):
        prog = parse("mesh a = sphere()\noptimize a\n  weld(1e-4)\n  simplify(0.2)\nplace a\n")
        opt_stmt = [s for s in prog.statements if isinstance(s, Optimize)][0]
        self.assertEqual([p.name for p in opt_stmt.passes], ["weld", "simplify"])

    def test_place_accepts_several_rotations(self):
        prog = parse('place a material m at (1, 2, 3) rot y 20 rot x -10 scale 2\n')
        place = [s for s in prog.statements if isinstance(s, Place)][0]
        self.assertEqual([axis for axis, _ in place.rots], ["y", "x"])

    def test_call_keywords(self):
        prog = parse("mesh a = sphere(radius: 2, segs: 8)\n")
        expr = prog.statements[0].expr
        self.assertIsInstance(expr, Call)
        self.assertEqual(set(expr.kwargs), {"radius", "segs"})

    def test_unknown_statement_is_reported_with_location(self):
        with self.assertRaises(PrismSyntaxError) as ctx:
            parse("mesh a = sphere()\nfrobnicate a\n")
        self.assertIn("unknown statement", str(ctx.exception))
        self.assertEqual(ctx.exception.line, 2)


class TestOptimisation(unittest.TestCase):
    def test_weld_merges_duplicated_vertices(self):
        m = box(1.0)
        doubled = Mesh(np.vstack([m.verts, m.verts]), np.vstack([m.faces, m.faces + 8]))
        self.assertEqual(doubled.nverts, 16)
        opt.weld(doubled, 1e-5)
        self.assertEqual(doubled.nverts, 8)
        self.assertEqual(doubled.ntris, 12, "the second copy of each face is a duplicate")

    def test_weld_drops_degenerate_faces(self):
        m = Mesh(np.array([[0.0, 0, 0], [1.0, 0, 0], [2.0, 0, 0], [1.0, 0, 1]]),
                 np.array([[0, 1, 2], [0, 1, 3], [1, 1, 3]]))
        self.assertEqual(m.ntris, 3)
        opt.weld(m, 1e-3)
        self.assertEqual(m.ntris, 1, "collinear and repeated-index faces are dropped")
        self.assertEqual(m.nverts, 3, "the welded duplicate vertex is gone")

    def test_dedupe_removes_repeated_triangles(self):
        m = box(1.0)
        doubled = Mesh(m.verts, np.vstack([m.faces, m.faces]))
        self.assertEqual(doubled.ntris, 24)
        opt.dedupe(doubled)
        self.assertEqual(doubled.ntris, 12)

    def test_builtins_are_outward_facing(self):
        for m in (sphere(1.0, 12, 8), box(1.0), torus(1.0, 0.3, 12, 8)):
            self.assertGreater(m.volume(), 0.0)

    def test_orient_makes_the_volume_positive(self):
        m = sphere(1.0, 12, 8)
        m.faces = m.faces[:, ::-1].copy()          # inside out
        self.assertLess(m.volume(), 0)
        opt.orient(m)
        self.assertGreater(m.volume(), 0)

    def test_orient_makes_winding_consistent(self):
        m = sphere(1.0, 10, 6)
        opt.weld(m, 1e-6)                          # merge the coincident pole vertices
        m.faces[::2] = m.faces[::2][:, ::-1]       # scramble half of them
        opt.orient(m)
        hist = valence(m)
        self.assertEqual(set(hist), {2}, "every edge should be shared by exactly two faces")

    def test_simplify_hits_the_target_and_stays_manifold(self):
        m = sphere(1.0, 48, 24)
        opt.weld(m, 1e-5)
        start = m.ntris
        opt.simplify(m, 0.1)
        self.assertLess(m.ntris, start * 0.12)
        self.assertGreater(m.ntris, start * 0.08)
        self.assertEqual(set(valence(m)), {2}, "decimation should keep the surface closed")
        radius = np.linalg.norm(m.verts, axis=1)
        self.assertLess(float(np.max(np.abs(radius - 1.0))), 0.05)

    def test_simplify_keeps_the_volume_close(self):
        m = sphere(1.0, 40, 20)
        opt.weld(m, 1e-5)
        opt.orient(m)
        before = m.volume()
        opt.simplify(m, 0.2)
        after = m.volume()
        self.assertLess(abs(after - before) / before, 0.08)

    def test_simplify_rejects_bad_ratios(self):
        with self.assertRaises(ValueError):
            opt.simplify(sphere(1, 8, 4), 0.0)

    def test_quantize_snaps_to_a_grid(self):
        m = torus(1.0, 0.3, 24, 12)
        before = m.nverts
        levels = (1 << 8) - 1
        lo, hi = m.bounds()
        extent = np.maximum(hi - lo, 1e-9)
        opt.quantize(m, 8)
        self.assertLessEqual(m.nverts, before)
        grid = (m.verts - lo) / extent * levels
        self.assertLess(float(np.max(np.abs(grid - np.round(grid)))), 1e-6)

    def test_smooth_sets_the_crease_angle(self):
        m = sphere(1, 8, 4)
        opt.crease(m, 55)
        self.assertEqual(m.crease, 55.0)


class TestRenderer(unittest.TestCase):
    def setUp(self):
        self.scene = Scene(64, 48, aa=1, bg=(0.0, 0.0, 0.0), eye=(0, 0, 4),
                           look=(0, 0, 0), fov=40)
        self.scene.suns = [SunLight(direction=(-0.4, -1.0, -0.5), intensity=1.0)]
        self.scene.objects = [SceneObject(mesh=sphere(1.0, 24, 12),
                                          material=Material(color=(0.8, 0.4, 0.2)))]

    def test_renders_an_image_of_the_right_size(self):
        info = render_scene(self.scene)
        self.assertEqual(info["image"].shape, (48, 64, 3))
        self.assertEqual(info["image"].dtype, np.uint8)

    def test_something_is_actually_drawn(self):
        info = render_scene(self.scene)
        self.assertGreater(float(info["image"].max()), 40)

    def test_centre_is_brighter_than_the_corner(self):
        img = render_scene(self.scene)["image"].astype(float)
        centre = img[24, 32].mean()
        corner = img[0, 0].mean()
        self.assertGreater(centre, corner + 10)

    def test_shadow_map_sees_an_occluder(self):
        blocker = plane(2.0, 1).translated((0, 1.0, 0))       # a roof
        ground = plane(4.0, 1)
        tris = np.concatenate([blocker.verts[blocker.faces], ground.verts[ground.faces]])
        sm = _build_shadow_map(tris, (-0.3, -1.0, -0.2), 128)
        under = np.array([[0.0, 0.01, 0.0]])
        outside = np.array([[3.0, 0.01, 3.0]])
        self.assertLess(sm.lookup(under, np.array([[0, 1, 0]]))[0], 0.5,
                        "point under the roof should be shadowed")
        self.assertGreater(sm.lookup(outside, np.array([[0, 1, 0]]))[0], 0.9,
                           "point away from the roof should be lit")

    def test_png_bytes(self):
        from prism.png import write_png
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "x.png")
            write_png(path, render_scene(self.scene)["image"])
            with open(path, "rb") as fh:
                data = fh.read()
            self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
            width, height = struct.unpack(">II", data[16:24])
            self.assertEqual((width, height), (64, 48))


class TestRuntime(unittest.TestCase):
    SRC = """
canvas 32 24 aa 1 bg #000000
camera at (0, 0, 4) look (0, 0, 0) fov 40
material m color #ff8800 spec 0.5 shine 20
mesh a = sphere(radius: 1, segs: 8, rings: 4)
optimize a
  weld(1e-5)
  simplify(0.5)
place a material m
render "{out}"
stats a
"""

    def test_end_to_end(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "shot.png")
            log = io.StringIO()
            result = run_source(self.SRC.replace("{out}", out), "test.prism", echo=True, out=log)
            self.assertTrue(os.path.exists(out))
            self.assertIn("a", result["meshes"])
            self.assertEqual(len(result["renders"]), 1)
            text = log.getvalue()
            self.assertIn("optimize a", text)
            self.assertIn("mesh", text)

    def test_unknown_mesh_is_a_friendly_error(self):
        with self.assertRaises(PrismRuntimeError) as ctx:
            run_source("place nope\n", echo=False, out=io.StringIO())
        self.assertIn("unknown mesh", str(ctx.exception))

    def test_unknown_pass_lists_the_valid_ones(self):
        src = "mesh a = sphere()\noptimize a frobnicate()\n"
        with self.assertRaises(PrismRuntimeError) as ctx:
            run_source(src, echo=False, out=io.StringIO())
        self.assertIn("weld", str(ctx.exception))

    def test_render_without_objects_is_an_error(self):
        with self.assertRaises(PrismRuntimeError) as ctx:
            run_source('render "x.png"\n', echo=False, out=io.StringIO())
        self.assertIn("nothing to render", str(ctx.exception))

    def test_arithmetic_on_vectors(self):
        src = "let a = (1, 2, 3)\nlet b = a * 2\nprint b\n"
        log = io.StringIO()
        run_source(src, echo=True, out=log)
        self.assertIn("2, 4, 6", log.getvalue())

    def test_obj_loader_handles_quads_and_negative_indices(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "quad.obj")
            with open(path, "w") as fh:
                fh.write("v 0 0 0\nv 1 0 0\nv 1 0 1\nv 0 0 1\nf 1 2 3 4\nf -4 -1 -2\n")
            m = load_obj(path)
            self.assertEqual(m.nverts, 4)
            self.assertEqual(m.ntris, 3)     # quad -> two triangles, then one more


if __name__ == "__main__":
    unittest.main()
