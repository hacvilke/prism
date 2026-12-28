"""PRISM parser: tokens -> AST.

The grammar is line-oriented. Every statement starts with a keyword and runs to
the end of its line (blank lines and `#` comments are free).
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any

from .lexer import Token, tokenize, PrismSyntaxError

# ---------------------------------------------------------------- expressions


@dataclass
class Expr:
    line: int = 0


@dataclass
class Num(Expr):
    value: float = 0.0


@dataclass
class Str(Expr):
    value: str = ""


@dataclass
class ColorLit(Expr):
    hex: str = "#000000"


@dataclass
class VecLit(Expr):
    comps: list[Expr] = field(default_factory=list)


@dataclass
class Var(Expr):
    name: str = ""


@dataclass
class Call(Expr):
    name: str = ""
    args: list[Expr] = field(default_factory=list)
    kwargs: dict[str, Expr] = field(default_factory=dict)


@dataclass
class Unary(Expr):
    op: str = "-"
    operand: Expr = None  # type: ignore[assignment]


@dataclass
class Binary(Expr):
    op: str = "+"
    left: Expr = None  # type: ignore[assignment]
    right: Expr = None  # type: ignore[assignment]


# ----------------------------------------------------------------- statements


@dataclass
class Stmt:
    line: int = 0


@dataclass
class Canvas(Stmt):
    width: Expr = None       # type: ignore[assignment]
    height: Expr = None      # type: ignore[assignment]
    aa: Expr | None = None
    bg: Expr | None = None


@dataclass
class Camera(Stmt):
    at: Expr | None = None
    look: Expr | None = None
    fov: Expr | None = None
    up: Expr | None = None


@dataclass
class Sun(Stmt):
    direction: Expr | None = None
    color: Expr | None = None
    intensity: Expr | None = None
    shadow: bool | None = None     # None = let the runtime pick


@dataclass
class PointLight(Stmt):
    name: str = ""
    at: Expr | None = None
    color: Expr | None = None
    power: Expr | None = None


@dataclass
class MaterialDecl(Stmt):
    name: str = ""
    color: Expr | None = None
    spec: Expr | None = None
    shine: Expr | None = None
    emissive: Expr | None = None


@dataclass
class MeshDecl(Stmt):
    name: str = ""
    expr: Expr = None        # type: ignore[assignment]


@dataclass
class Let(Stmt):
    name: str = ""
    expr: Expr = None        # type: ignore[assignment]


@dataclass
class Pass:
    name: str = ""
    args: list[Expr] = field(default_factory=list)
    line: int = 0


@dataclass
class Optimize(Stmt):
    target: str = ""
    passes: list[Pass] = field(default_factory=list)


@dataclass
class Place(Stmt):
    mesh: str = ""
    material: str | None = None
    at: Expr | None = None
    rots: list[tuple[str, Expr]] = field(default_factory=list)
    scale: Expr | None = None


@dataclass
class Render(Stmt):
    path: str = ""


@dataclass
class Stats(Stmt):
    target: str | None = None


@dataclass
class Print(Stmt):
    expr: Expr = None        # type: ignore[assignment]


@dataclass
class Program:
    statements: list[Stmt] = field(default_factory=list)
    source_name: str = ""


# -------------------------------------------------------------------- parser


class Parser:
    def __init__(self, tokens: list[Token], source: str, source_name: str = "<source>"):
        self.tokens = tokens
        self.pos = 0
        self.lines = source.split("\n")
        self.source_name = source_name

    # -- token helpers -----------------------------------------------------
    def peek(self, offset: int = 0) -> Token:
        idx = min(self.pos + offset, len(self.tokens) - 1)
        return self.tokens[idx]

    def advance(self) -> Token:
        tok = self.tokens[self.pos]
        self.pos += 1
        return tok

    def at_end_of_line(self) -> bool:
        return self.peek().kind in ("NEWLINE", "EOF")

    def skip_newlines(self) -> None:
        while self.peek().kind == "NEWLINE":
            self.pos += 1

    def source_line(self, line: int) -> str:
        if 1 <= line <= len(self.lines):
            return self.lines[line - 1]
        return ""

    def error(self, message: str, tok: Token | None = None):
        tok = tok or self.peek()
        raise PrismSyntaxError(message, tok.line, tok.col, self.source_line(tok.line))

    def expect_symbol(self, sym: str) -> Token:
        tok = self.peek()
        if tok.kind != "SYMBOL" or tok.value != sym:
            self.error(f"expected {sym!r} but found {self.describe(tok)}")
        return self.advance()

    def expect_ident(self, what: str = "identifier") -> Token:
        tok = self.peek()
        if tok.kind != "IDENT":
            self.error(f"expected {what} but found {self.describe(tok)}")
        return self.advance()

    @staticmethod
    def describe(tok: Token) -> str:
        if tok.kind == "NEWLINE":
            return "end of line"
        if tok.kind == "EOF":
            return "end of file"
        return f"{tok.value!r}"

    def word_is(self, word: str) -> bool:
        tok = self.peek()
        return tok.kind == "IDENT" and tok.value == word

    def take_word(self, word: str) -> bool:
        if self.word_is(word):
            self.advance()
            return True
        return False

    # -- expressions -------------------------------------------------------
    def parse_expr(self) -> Expr:
        return self.parse_additive()

    def parse_additive(self) -> Expr:
        node = self.parse_multiplicative()
        while True:
            tok = self.peek()
            if tok.kind == "SYMBOL" and tok.value in "+-":
                self.advance()
                node = Binary(op=tok.value, left=node, right=self.parse_multiplicative(), line=tok.line)
            else:
                return node

    def parse_multiplicative(self) -> Expr:
        node = self.parse_unary()
        while True:
            tok = self.peek()
            if tok.kind == "SYMBOL" and tok.value in "*/%":
                self.advance()
                node = Binary(op=tok.value, left=node, right=self.parse_unary(), line=tok.line)
            else:
                return node

    def parse_unary(self) -> Expr:
        tok = self.peek()
        if tok.kind == "SYMBOL" and tok.value == "-":
            self.advance()
            return Unary(op="-", operand=self.parse_unary(), line=tok.line)
        return self.parse_primary()

    def parse_primary(self) -> Expr:
        tok = self.peek()
        if tok.kind == "NUMBER":
            self.advance()
            return Num(value=tok.value, line=tok.line)
        if tok.kind == "STRING":
            self.advance()
            return Str(value=tok.value, line=tok.line)
        if tok.kind == "COLOR":
            self.advance()
            return ColorLit(hex=tok.value, line=tok.line)
        if tok.kind == "SYMBOL" and tok.value == "(":
            self.advance()
            comps = [self.parse_expr()]
            while self.peek().kind == "SYMBOL" and self.peek().value == ",":
                self.advance()
                comps.append(self.parse_expr())
            self.expect_symbol(")")
            if len(comps) == 1:
                return comps[0]
            return VecLit(comps=comps, line=tok.line)
        if tok.kind == "IDENT":
            self.advance()
            if self.peek().kind == "SYMBOL" and self.peek().value == "(":
                self.advance()
                args: list[Expr] = []
                kwargs: dict[str, Expr] = {}
                while not (self.peek().kind == "SYMBOL" and self.peek().value == ")"):
                    if self.peek().kind == "IDENT" and self.peek(1).kind == "SYMBOL" and self.peek(1).value == ":":
                        key = self.advance().value
                        self.advance()  # ':'
                        kwargs[key] = self.parse_expr()
                    else:
                        args.append(self.parse_expr())
                    if self.peek().kind == "SYMBOL" and self.peek().value == ",":
                        self.advance()
                    elif not (self.peek().kind == "SYMBOL" and self.peek().value == ")"):
                        self.error("expected ',' or ')' in argument list")
                self.advance()  # ')'
                return Call(name=tok.value, args=args, kwargs=kwargs, line=tok.line)
            return Var(name=tok.value, line=tok.line)
        self.error(f"unexpected {self.describe(tok)}", tok)

    # -- a keyed-argument statement body -----------------------------------
    def parse_keyed(self, handlers: dict[str, Any], allow_positional=None):
        """Collect `word args...` pairs until end of line. Each handler decides
        how many expressions it consumes."""
        out: dict[str, Any] = {}
        positional = []
        while not self.at_end_of_line():
            tok = self.peek()
            if allow_positional is not None and tok.kind in ("NUMBER", "STRING", "COLOR") or (
                allow_positional is not None and tok.kind == "SYMBOL" and tok.value == "("
            ):
                positional.append(self.parse_expr())
                continue
            if tok.kind != "IDENT":
                self.error(f"expected a keyword like {', '.join(sorted(handlers))}")
            word = self.advance().value
            if word not in handlers:
                self.error(f"unknown keyword {word!r} in this statement", tok)
            out[word] = handlers[word]()
        return out, positional

    # -- statements --------------------------------------------------------
    def parse_program(self) -> Program:
        prog = Program(source_name=self.source_name)
        self.skip_newlines()
        while self.peek().kind != "EOF":
            stmt = self.parse_statement()
            if stmt is not None:
                prog.statements.append(stmt)
            self.skip_newlines()
        return prog

    def parse_statement(self) -> Stmt | None:
        tok = self.peek()
        if tok.kind != "IDENT":
            self.error(f"expected a statement keyword but found {self.describe(tok)}")
        word = tok.value

        if word == "canvas":
            self.advance()
            out, pos = self.parse_keyed(
                {"aa": self.parse_expr, "bg": self.parse_expr}, allow_positional=True
            )
            if len(pos) < 2:
                self.error("canvas needs a width and a height", tok)
            return Canvas(line=tok.line, width=pos[0], height=pos[1], aa=out.get("aa"), bg=out.get("bg"))

        if word == "camera":
            self.advance()
            out, _ = self.parse_keyed(
                {"at": self.parse_expr, "look": self.parse_expr, "fov": self.parse_expr, "up": self.parse_expr}
            )
            return Camera(line=tok.line, at=out.get("at"), look=out.get("look"),
                          fov=out.get("fov"), up=out.get("up"))

        if word == "sun":
            self.advance()
            out: dict = {}
            shadow: bool | None = None
            while not self.at_end_of_line():
                wtok = self.peek()
                if wtok.kind != "IDENT":
                    self.error("expected dir, color, intensity, shadow or noshadow")
                w = self.advance().value
                if w in ("dir", "direction"):
                    out["dir"] = self.parse_expr()
                elif w == "color":
                    out["color"] = self.parse_expr()
                elif w == "intensity":
                    out["intensity"] = self.parse_expr()
                elif w == "shadow":
                    shadow = True
                elif w == "noshadow":
                    shadow = False
                else:
                    self.error(f"unknown keyword {w!r} in sun (try dir, color, intensity, shadow)", wtok)
            return Sun(line=tok.line, direction=out.get("dir"),
                       color=out.get("color"), intensity=out.get("intensity"), shadow=shadow)

        if word == "light":
            self.advance()
            name = self.expect_ident("a light name")
            out, _ = self.parse_keyed(
                {"at": self.parse_expr, "color": self.parse_expr, "power": self.parse_expr}
            )
            return PointLight(line=tok.line, name=name.value, at=out.get("at"),
                              color=out.get("color"), power=out.get("power"))

        if word == "material":
            self.advance()
            name = self.expect_ident("a material name")
            out, _ = self.parse_keyed(
                {"color": self.parse_expr, "spec": self.parse_expr, "shine": self.parse_expr,
                 "emissive": self.parse_expr}
            )
            return MaterialDecl(line=tok.line, name=name.value, color=out.get("color"),
                                spec=out.get("spec"), shine=out.get("shine"),
                                emissive=out.get("emissive"))

        if word in ("mesh", "let"):
            self.advance()
            name = self.expect_ident("a name")
            self.expect_symbol("=")
            expr = self.parse_expr()
            if word == "mesh":
                return MeshDecl(line=tok.line, name=name.value, expr=expr)
            return Let(line=tok.line, name=name.value, expr=expr)

        if word == "load":
            self.advance()
            name = self.expect_ident("a mesh name")
            self.take_word("from")
            path_tok = self.peek()
            if path_tok.kind != "STRING":
                self.error("load expects a quoted .obj path")
            self.advance()
            return MeshDecl(line=tok.line, name=name.value,
                            expr=Call(name="obj", args=[Str(value=path_tok.value, line=path_tok.line)], kwargs={},
                                      line=path_tok.line))

        if word == "optimize":
            self.advance()
            target = self.expect_ident("a mesh name")
            passes: list[Pass] = []

            def parse_pass() -> Pass:
                ptok = self.expect_ident("an optimization pass")
                args: list[Expr] = []
                if self.peek().kind == "SYMBOL" and self.peek().value == "(":
                    self.advance()
                    while not (self.peek().kind == "SYMBOL" and self.peek().value == ")"):
                        args.append(self.parse_expr())
                        if self.peek().kind == "SYMBOL" and self.peek().value == ",":
                            self.advance()
                    self.advance()
                return Pass(name=ptok.value, args=args, line=ptok.line)

            while not self.at_end_of_line():
                passes.append(parse_pass())
            # a pipeline may continue on the following lines, one pass per line,
            # for as long as each line starts with a pass the language knows
            from .optimize import PASSES
            while True:
                save = self.pos
                self.skip_newlines()
                tok2 = self.peek()
                if tok2.kind == "IDENT" and tok2.value in PASSES:
                    passes.append(parse_pass())
                else:
                    self.pos = save
                    break
            if not passes:
                self.error("optimize needs at least one pass, e.g. `optimize foo weld(1e-4) simplify(0.2)`")
            return Optimize(line=tok.line, target=target.value, passes=passes)

        if word == "place":
            self.advance()
            name = self.expect_ident("a mesh name")

            def parse_rot():
                axis_tok = self.expect_ident("an axis (x, y or z)")
                return (axis_tok.value, self.parse_expr())

            def rot_handler():
                return parse_rot()

            rots: list[tuple[str, Expr]] = []
            out: dict = {}
            while not self.at_end_of_line():
                wtok = self.peek()
                if wtok.kind != "IDENT":
                    self.error("expected material, at, rot or scale")
                word = self.advance().value
                if word == "material":
                    out["material"] = self.expect_ident("a material name").value
                elif word == "at":
                    out["at"] = self.parse_expr()
                elif word == "scale":
                    out["scale"] = self.parse_expr()
                elif word == "rot":
                    rots.append(parse_rot())
                else:
                    self.error(f"unknown keyword {word!r} in place (try material, at, rot, scale)", wtok)
            return Place(line=tok.line, mesh=name.value, material=out.get("material"),
                         at=out.get("at"), rots=rots, scale=out.get("scale"))

        if word == "render":
            self.advance()
            path_tok = self.peek()
            if path_tok.kind != "STRING":
                self.error("render expects a quoted output path, e.g. render \"out.png\"")
            self.advance()
            return Render(line=tok.line, path=path_tok.value)

        if word == "stats":
            self.advance()
            target = None
            if self.peek().kind == "IDENT" and not self.at_end_of_line():
                target = self.advance().value
            return Stats(line=tok.line, target=target)

        if word == "print":
            self.advance()
            return Print(line=tok.line, expr=self.parse_expr())

        self.error(f"unknown statement {word!r}", tok)


def parse(source: str, source_name: str = "<source>") -> Program:
    return Parser(tokenize(source), source, source_name).parse_program()
