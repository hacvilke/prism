"""PRISM tokenizer.

Line-oriented: newlines are statement separators. `#rrggbb` (exactly six hex
digits) is a colour literal; any other `#` starts a comment that runs to the end
of the line. This is a deliberate design choice so that comments and colours can
share a character: the language spec calls it "six digits or silence".
"""

from __future__ import annotations

from dataclasses import dataclass

SYMBOLS = set("()[],=:+-*/%<>")

KEYWORDS = {
    "canvas", "camera", "sun", "light", "material", "mesh", "load", "let",
    "optimize", "place", "render", "stats", "print", "view", "at", "look",
    "color", "spec", "shine", "power", "intensity", "dir", "aa", "bg", "fov",
    "material_at", "rot", "scale", "axis", "x", "y", "z", "radians",
}


class PrismSyntaxError(Exception):
    def __init__(self, message: str, line: int, col: int, source_line: str = ""):
        self.line = line
        self.col = col
        self.source_line = source_line
        pad = " " * max(0, col - 1)
        detail = f"\n  {source_line}\n  {pad}^" if source_line else ""
        super().__init__(f"line {line}, col {col}: {message}{detail}")


@dataclass
class Token:
    kind: str      # NUMBER STRING COLOR IDENT SYMBOL NEWLINE EOF
    value: object
    line: int
    col: int

    def __repr__(self) -> str:  # pragma: no cover - debugging aid
        return f"{self.kind}({self.value!r})@{self.line}:{self.col}"


def _is_hex(c: str) -> bool:
    return len(c) == 1 and c in "0123456789abcdefABCDEF"


def tokenize(source: str) -> list[Token]:
    lines = source.split("\n")
    tokens: list[Token] = []
    for lineno, raw in enumerate(lines, start=1):
        i, n = 0, len(raw)
        while i < n:
            c = raw[i]
            if c in " \t\r":
                i += 1
                continue

            # colour literal vs. comment
            if c == "#":
                chunk = raw[i + 1:i + 7]
                after = raw[i + 7] if i + 7 < n else ""
                if len(chunk) == 6 and all(_is_hex(h) for h in chunk) and not _is_hex(after) and after != "#":
                    tokens.append(Token("COLOR", "#" + chunk.lower(), lineno, i + 1))
                    i += 7
                    continue
                break  # comment: rest of line

            if c == '"':
                j = i + 1
                buf = []
                while j < n and raw[j] != '"':
                    if raw[j] == "\\" and j + 1 < n:
                        esc = raw[j + 1]
                        buf.append({"n": "\n", "t": "\t", '"': '"', "\\": "\\"}.get(esc, esc))
                        j += 2
                        continue
                    buf.append(raw[j])
                    j += 1
                if j >= n:
                    raise PrismSyntaxError("unterminated string", lineno, i + 1, raw)
                tokens.append(Token("STRING", "".join(buf), lineno, i + 1))
                i = j + 1
                continue

            if c.isdigit() or (c == "." and i + 1 < n and raw[i + 1].isdigit()):
                j = i
                seen_dot = False
                while j < n:
                    ch = raw[j]
                    if ch.isdigit():
                        j += 1
                    elif ch == "." and not seen_dot:
                        seen_dot = True
                        j += 1
                    else:
                        break
                if j < n and raw[j] in "eE":
                    k = j + 1
                    if k < n and raw[k] in "+-":
                        k += 1
                    if k < n and raw[k].isdigit():
                        j = k
                        while j < n and raw[j].isdigit():
                            j += 1
                tokens.append(Token("NUMBER", float(raw[i:j]), lineno, i + 1))
                i = j
                continue

            if c.isalpha() or c == "_":
                j = i
                while j < n and (raw[j].isalnum() or raw[j] == "_"):
                    j += 1
                tokens.append(Token("IDENT", raw[i:j], lineno, i + 1))
                i = j
                continue

            if c in SYMBOLS:
                tokens.append(Token("SYMBOL", c, lineno, i + 1))
                i += 1
                continue

            raise PrismSyntaxError(f"unexpected character {c!r}", lineno, i + 1, raw)

        tokens.append(Token("NEWLINE", "\n", lineno, n + 1))
    tokens.append(Token("EOF", None, len(lines), 0))
    return tokens
