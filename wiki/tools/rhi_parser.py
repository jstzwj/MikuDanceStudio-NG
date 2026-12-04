"""Lightweight declaration parser for the MikuDanceStudio RHI headers.

This is deliberately not a C++ compiler front end. It understands the subset of
C++ used by ``src/render/rhi/include/mikudancestudio/rhi*.hpp``: enums, structs/classes with
public members, aliases, constants and free functions. Comments immediately
above a declaration become its documentation.

The parser never needs a compiler or platform SDK, so ``gen_rhi_docs.py`` can
run on any machine that can check out the repository.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from pathlib import Path

# ---------------------------------------------------------------------------
# Tokenizer
# ---------------------------------------------------------------------------


@dataclass(slots=True)
class Token:
    text: str
    line: int
    pos: int
    kind: str = "punct"


@dataclass(slots=True)
class Comment:
    start_line: int
    end_line: int
    text: str
    trailing: bool = False


@dataclass(slots=True)
class CommentIndex:
    leading: dict[int, str] = field(default_factory=dict)
    trailing: dict[int, str] = field(default_factory=dict)


IDENT_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
NUMBER_RE = re.compile(
    r"0[xX][0-9a-fA-F]+[uUlL]*|(?:\d+\.\d*|\.\d+|\d+)(?:[eE][+-]?\d+)?[uUlLfF]*"
)

MODIFIERS = {
    "virtual",
    "inline",
    "explicit",
    "constexpr",
    "consteval",
    "friend",
    "static",
    "extern",
    "mutable",
    "constinit",
}

TYPE_KEYWORDS = {
    "void",
    "bool",
    "char",
    "short",
    "int",
    "long",
    "float",
    "double",
    "signed",
    "unsigned",
    "wchar_t",
    "char8_t",
    "char16_t",
    "char32_t",
    "size_t",
    "ptrdiff_t",
}


def _normalize_comment(lines: list[str]) -> str:
    parts = []
    for line in lines:
        text = line.strip()
        if text.startswith("*"):
            text = text[1:].strip()
        parts.append(text)
    return " ".join(part for part in parts if part).strip()


def tokenize(source: str) -> tuple[list[Token], list[Comment]]:
    tokens: list[Token] = []
    comments: list[Comment] = []
    i = 0
    n = len(source)
    line = 1
    bol = True

    while i < n:
        c = source[i]

        if c == "\n":
            line += 1
            i += 1
            bol = True
            continue
        if c in " \t\r\f\v":
            i += 1
            continue

        # Preprocessor directives are removed. Both #if/#else branches are
        # parsed; duplicate declarations are de-duplicated by the caller.
        if c == "#" and bol:
            j = i
            while j < n:
                if source[j] == "\\" and j + 1 < n and source[j + 1] == "\n":
                    line += 1
                    j += 2
                    bol = False
                    continue
                if source[j] == "\n":
                    break
                j += 1
            i = j
            bol = True
            continue

        if c == "/" and i + 1 < n and source[i + 1] == "/":
            start = line
            j = source.find("\n", i)
            if j == -1:
                j = n
            text = source[i + 2 : j]
            trailing = not bol
            comments.append(Comment(start, start, _normalize_comment([text]), trailing))
            i = j
            bol = False
            continue

        if c == "/" and i + 1 < n and source[i + 1] == "*":
            start = line
            j = source.find("*/", i + 2)
            if j == -1:
                j = n - 2
            body = source[i + 2 : j]
            line += body.count("\n")
            comments.append(
                Comment(start, line, _normalize_comment(body.splitlines()), not bol)
            )
            i = j + 2
            bol = False
            continue

        bol = False

        if c in ('"', "'"):
            quote = c
            j = i + 1
            while j < n:
                ch = source[j]
                if ch == "\\":
                    j += 2
                    continue
                if ch == quote:
                    j += 1
                    break
                if ch == "\n":
                    line += 1
                j += 1
            tokens.append(Token(source[i:j], line, i, "string"))
            i = j
            continue

        match = IDENT_RE.match(source, i)
        if match:
            tokens.append(Token(match.group(0), line, i, "ident"))
            i = match.end()
            continue

        if c.isdigit() or (c == "." and i + 1 < n and source[i + 1].isdigit()):
            match = NUMBER_RE.match(source, i)
            if match:
                tokens.append(Token(match.group(0), line, i, "number"))
                i = match.end()
                continue

        if c == ":" and i + 1 < n and source[i + 1] == ":":
            tokens.append(Token("::", line, i, "punct"))
            i += 2
            continue
        tokens.append(Token(c, line, i, "punct"))
        i += 1

    return tokens, comments


def build_comment_index(comments: list[Comment]) -> CommentIndex:
    """Group consecutive line comments and index them by line.

    Leading comments are indexed by the line *after* the block; trailing
    comments are indexed by their starting line (the declaration's last line).
    """
    index = CommentIndex()
    ordered = sorted(comments, key=lambda c: (c.start_line, c.text))
    blocks: list[tuple[int, int, list[str]]] = []
    for comment in ordered:
        if (
            blocks
            and comment.start_line == blocks[-1][1] + 1
            and comment.text
            and not comment.trailing
        ):
            blocks[-1] = (blocks[-1][0], comment.end_line, blocks[-1][2] + [comment.text])
        else:
            blocks.append((comment.start_line, comment.end_line, [comment.text]))
    for start, end, lines in blocks:
        index.leading[end + 1] = " ".join(line for line in lines if line).strip()
    for comment in comments:
        if comment.trailing and comment.text:
            index.trailing[comment.start_line] = comment.text
    return index


# ---------------------------------------------------------------------------
# Parsed model
# ---------------------------------------------------------------------------


@dataclass(slots=True)
class Parameter:
    type: str
    name: str = ""
    default: str = ""


@dataclass(slots=True)
class Member:
    kind: str  # field | method | constant
    name: str
    line: int
    doc: str = ""
    type: str = ""
    default: str = ""
    signature: str = ""
    return_type: str = ""
    params: list[Parameter] = field(default_factory=list)
    qualifiers: str = ""
    modifiers: str = ""
    template: str = ""
    virtual: bool = False
    static: bool = False
    pure: bool = False
    explicit: bool = False
    access: str = "public"
    overload: int = 0


@dataclass(slots=True)
class EnumValue:
    name: str
    value: str
    doc: str = ""
    line: int = 0


@dataclass(slots=True)
class Declaration:
    kind: str  # enum | struct | class | alias | function | constant
    name: str
    line: int
    file: str
    namespace: list[str]
    doc: str = ""
    declaration: str = ""
    scope: str = ""  # enclosing type for nested types
    template: str = ""
    bases: list[str] = field(default_factory=list)
    values: list[EnumValue] = field(default_factory=list)
    members: list[Member] = field(default_factory=list)
    nested: list[str] = field(default_factory=list)
    underlying: str = ""
    value: str = ""
    signature: str = ""
    return_type: str = ""
    params: list[Parameter] = field(default_factory=list)
    qualifiers: str = ""
    modifiers: str = ""
    access: str = "public"

    @property
    def key(self) -> str:
        parts = list(self.namespace)
        if parts and parts[0] == "mikudancestudio":
            parts = parts[1:]
        if self.scope:
            parts.extend(self.scope.split("::"))
        parts.append(self.name)
        return "::".join(parts)

    @property
    def qualified_name(self) -> str:
        parts = list(self.namespace)
        if not parts or parts[0] != "mikudancestudio":
            parts.insert(0, "mikudancestudio")
        if self.scope:
            parts.extend(self.scope.split("::"))
        parts.append(self.name)
        return "::".join(parts)


# ---------------------------------------------------------------------------
# Parser
# ---------------------------------------------------------------------------


class Parser:
    def __init__(self, source: str, rel_path: str):
        self.source = source
        self.rel_path = rel_path
        self.tokens, comments = tokenize(source)
        self.comments = build_comment_index(comments)
        self.i = 0
        self.namespace: list[str] = []
        self.declarations: list[Declaration] = []
        self._overloads: dict[str, int] = {}

    # -- token helpers ------------------------------------------------------
    def peek(self, offset: int = 0) -> Token | None:
        idx = self.i + offset
        return self.tokens[idx] if idx < len(self.tokens) else None

    def text(self, offset: int = 0) -> str:
        token = self.peek(offset)
        return token.text if token else ""

    def at_end(self) -> bool:
        return self.i >= len(self.tokens)

    def source_slice(self, start: int, end: int) -> str:
        """Exact source text from token ``start`` through token ``end``."""
        if start > end:
            return ""
        first = self.tokens[start]
        last = self.tokens[end]
        raw = self.source[first.pos : last.pos + len(last.text)]
        raw = re.sub(r"\s+", " ", raw)
        raw = re.sub(r"\s*::\s*", "::", raw)
        raw = re.sub(r"\s*([,;>)\]])", r"\1", raw)
        raw = re.sub(r"([([<])\s*", r"\1", raw)
        raw = re.sub(r"\s*([*&])(?=[A-Za-z_(])", r"\1", raw)
        return raw.strip()

    def doc_for(self, line: int, end_line: int | None = None) -> str:
        doc = self.comments.leading.get(line, "")
        if end_line is not None:
            trailing = self.comments.trailing.get(end_line, "")
            if trailing:
                doc = (doc + " " + trailing).strip()
        return doc

    def split_doc(self, doc: str) -> tuple[str, list[str]]:
        return doc, []

    # -- brace / angle helpers ---------------------------------------------
    @staticmethod
    def is_operator_symbol(token: Token) -> bool:
        return token.text in {
            "=",
            "==",
            "!=",
            "<",
            "<=",
            ">",
            ">=",
            "+",
            "-",
            "*",
            "/",
            "%",
            "^",
            "&",
            "|",
            "~",
            "!",
            "[]",
            "()",
            "++",
            "--",
            "<<",
            ">>",
        }

    def scan_angle(self, start: int) -> int:
        """Return the index just past a balanced ``<...>`` group."""
        depth = 0
        i = start
        previous = ""
        while i < len(self.tokens):
            token = self.tokens[i]
            if token.text == "operator":
                i += 1
                # Consume the operator symbol, for example operator< or operator|.
                if i < len(self.tokens):
                    i += 1
                previous = "operator"
                continue
            if token.text == "<":
                depth += 1
            elif token.text == ">":
                depth -= 1
                if depth == 0:
                    return i + 1
            i += 1
            previous = token.text
        return i

    def collect_template(self) -> str:
        start = self.i
        assert self.text() == "template"
        self.i += 1
        if self.text() != "<":
            return ""
        self.i = self.scan_angle(self.i)
        return self.source_slice(start, self.i - 1)

    # -- top level ----------------------------------------------------------
    def parse(self) -> list[Declaration]:
        while not self.at_end():
            self.parse_item(container=None)
        return self.declarations

    def parse_item(self, container: Declaration | None) -> None:
        if self.at_end():
            return
        token = self.peek()
        assert token is not None
        text = token.text

        if text == "}":
            return
        if text == ";":
            self.i += 1
            return
        if text == "namespace":
            self.parse_namespace()
            return
        if text == "template":
            start = self.i
            template = self.collect_template()
            if self.at_end():
                return
            self.parse_item(container)
            # Attach template text to the declaration emitted by the recursive
            # call, if any.
            for declaration in reversed(self.declarations):
                if declaration.line >= self.tokens[start].line:
                    if not declaration.template:
                        declaration.template = template
                    break
            return
        if text in {"enum", "struct", "class"}:
            self.parse_type(container, access="public")
            return
        if text == "using":
            self.parse_using(container)
            return
        if text == "typedef":
            self.skip_to_semicolon()
            return
        if text == "static_assert":
            self.skip_to_semicolon()
            return
        if text == "friend":
            self.i += 1
            self.parse_declaration(container, friend=True)
            return
        if text in {"public", "private", "protected"} and self.text(1) == ":":
            self.i += 2
            return
        self.parse_declaration(container)

    def skip_to_semicolon(self) -> None:
        depth = 0
        while not self.at_end():
            text = self.text()
            if text == "{":
                depth += 1
            elif text == "}":
                depth -= 1
            elif text == ";" and depth <= 0:
                self.i += 1
                return
            self.i += 1

    def parse_namespace(self) -> None:
        assert self.text() == "namespace"
        self.i += 1
        parts: list[str] = []
        while not self.at_end() and self.text() != "{":
            text = self.text()
            if IDENT_RE.fullmatch(text):
                parts.append(text)
            self.i += 1
        if self.at_end():
            return
        self.i += 1  # {
        self.namespace.extend(parts)
        while not self.at_end():
            if self.text() == "}":
                self.i += 1
                break
            self.parse_item(None)
        if parts:
            del self.namespace[-len(parts) :]

    # -- enums --------------------------------------------------------------
    def parse_type(self, container: Declaration | None, access: str = "public") -> None:
        start = self.i
        keyword = self.text()
        self.i += 1
        if keyword == "enum" and self.text() in {"class", "struct"}:
            # enum class / enum struct: the elaborated keyword is not the name.
            self.i += 1
        name = self.text()
        if not IDENT_RE.fullmatch(name):
            self.skip_to_semicolon()
            return
        self.i += 1

        bases: list[str] = []
        while not self.at_end() and self.text() not in {"{", ";"}:
            if self.text() == ":":
                self.i += 1
                while not self.at_end() and self.text() not in {"{", ";", ","}:
                    bases.append(self.text())
                    self.i += 1
                continue
            self.i += 1

        if self.at_end() or self.text() == ";":
            self.i += 1  # forward declaration, nothing to document
            return

        # Enter the body.
        assert self.text() == "{"
        self.i += 1
        declaration = Declaration(
            kind="enum" if keyword == "enum" else ("struct" if keyword == "struct" else "class"),
            name=name,
            line=self.tokens[start].line,
            file=self.rel_path,
            namespace=list(self.namespace),
            doc=self.doc_for(self.tokens[start].line),
            # Declaration text ends before the body so the reference shows
            # "struct Foo : public Bar" instead of an unfinished "{".
            declaration=self.source_slice(start, self.i - 2),
            scope="::".join(self._container_names(container)),
            bases=[b for b in bases if b != ""],
        )

        if keyword == "enum":
            self.parse_enum_body(declaration)
        else:
            self.parse_class_body(declaration)

        # Consume the trailing semicolon.
        if not self.at_end() and self.text() == ";":
            self.i += 1

        if container is None or access == "public":
            self.publish(declaration, container)

    def _container_names(self, container: Declaration | None) -> list[str]:
        if container is None:
            return []
        parts = []
        if container.scope:
            parts.append(container.scope)
        parts.append(container.name)
        return parts

    def parse_enum_body(self, declaration: Declaration) -> None:
        while not self.at_end() and self.text() != "}":
            # Skip blank commas.
            if self.text() == ",":
                self.i += 1
                continue
            name_token = self.peek()
            if name_token is None:
                break
            if not IDENT_RE.fullmatch(name_token.text):
                self.i += 1
                continue
            name = name_token.text
            line = name_token.line
            self.i += 1
            value = ""
            if self.text() == "=":
                self.i += 1
                value_start = self.i
                depth = 0
                while not self.at_end() and not (
                    depth == 0 and self.text() in {",", "}"}
                ):
                    text = self.text()
                    if text in {"(", "[", "{"}:
                        depth += 1
                    elif text in {")", "]", "}"}:
                        depth -= 1
                    self.i += 1
                value = self.source_slice(value_start, self.i - 1)
            declaration.values.append(
                EnumValue(name=name, value=value, doc=self.doc_for(line), line=line)
            )
            if self.text() == ",":
                self.i += 1
        if not self.at_end() and self.text() == "}":
            self.i += 1
        self.fill_enum_values(declaration)

    @staticmethod
    def fill_enum_values(declaration: Declaration) -> None:
        next_value = 0
        known = True
        for value in declaration.values:
            if value.value:
                try:
                    next_value = int(value.value, 0)
                    known = True
                except ValueError:
                    known = False
            elif known:
                value.value = str(next_value)
            if known:
                next_value += 1

    # -- class / struct body -------------------------------------------------
    def parse_class_body(self, declaration: Declaration) -> None:
        access = "public" if declaration.kind == "struct" else "private"
        while not self.at_end() and self.text() != "}":
            text = self.text()
            if text == ";":
                self.i += 1
                continue
            if text in {"public", "private", "protected"} and self.text(1) == ":":
                access = text
                self.i += 2
                continue
            if text == "template":
                template_start = self.i
                template = self.collect_template()
                if self.at_end():
                    break
                # Only functions can be templates in this subset.
                before = len(self.declarations)
                self.parse_declaration(declaration, force_template=template)
                for index in range(before, len(self.declarations)):
                    self.declarations[index].access = access
                continue
            if text in {"enum", "struct", "class"}:
                self.parse_type(declaration, access=access)
                declaration.nested = [
                    d.key for d in self.declarations if d.scope.endswith(declaration.name)
                    and d.scope.split("::")[-1] == declaration.name
                ]
                continue
            if text == "using":
                self.parse_using(declaration, access=access)
                continue
            if text == "static_assert":
                self.skip_to_semicolon()
                continue
            if text == "friend":
                self.i += 1
                self.parse_declaration(declaration, friend=True, access=access)
                continue
            if text == "~" and self.text(1):
                # Destructor.
                self.parse_declaration(declaration, access=access)
                continue
            self.parse_declaration(declaration, access=access)
        if not self.at_end() and self.text() == "}":
            self.i += 1

    # -- using ---------------------------------------------------------------
    def parse_using(self, container: Declaration | None, access: str = "public") -> None:
        start = self.i
        self.i += 1
        name = self.text()
        if not IDENT_RE.fullmatch(name):
            self.skip_to_semicolon()
            return
        self.i += 1
        if self.text() != "=":
            self.skip_to_semicolon()
            return
        self.i += 1
        value_start = self.i
        depth = 0
        angle = 0
        while not self.at_end():
            text = self.text()
            if text in {"(", "[", "{"}:
                depth += 1
            elif text in {")", "]", "}"}:
                depth -= 1
            elif text == "<":
                angle += 1
            elif text == ">":
                angle = max(0, angle - 1)
            elif text == ";" and depth == 0 and angle == 0:
                break
            self.i += 1
        underlying = self.source_slice(value_start, self.i - 1)
        line = self.tokens[start].line
        if container is None:
            self.publish(
                Declaration(
                    kind="alias",
                    name=name,
                    line=line,
                    file=self.rel_path,
                    namespace=list(self.namespace),
                    doc=self.doc_for(line),
                    underlying=underlying,
                    declaration=f"using {name} = {underlying}",
                    access=access,
                ),
                None,
            )
        elif access in {"public"}:
            # Public nested aliases are part of the type contract.
            container.members.append(
                Member(
                    kind="alias",
                    name=name,
                    line=line,
                    doc=self.doc_for(line),
                    type=underlying,
                    default=underlying,
                    signature=f"using {name} = {underlying}",
                    access=access,
                )
            )
        if not self.at_end() and self.text() == ";":
            self.i += 1

    # -- declarations --------------------------------------------------------
    def scan_declaration(self, start: int) -> tuple[str, int, int, int, int]:
        """Analyze one field/function declaration.

        Returns ``(kind, end_index, paren_start, paren_end, sig_end)`` where
        ``end_index`` points at the terminating ``;`` or the closing brace of an
        inline body, and ``sig_end`` is the last token of the signature.
        """
        i = start
        par = bra = brk = ang = 0
        paren_start = paren_end = -1
        after_params = False
        seen_equal = False
        previous = ""
        while i < len(self.tokens):
            token = self.tokens[i]
            text = token.text
            if text == "operator":
                # Skip an operator name so '<' or '>' is not read as a template
                # bracket. The following symbol, if any, is part of the name.
                i += 1
                if i < len(self.tokens) and self.tokens[i].text in {"[", "("}:
                    opener = self.tokens[i].text
                    closer = "]" if opener == "[" else ")"
                    i += 1
                    if i < len(self.tokens) and self.tokens[i].text == closer:
                        i += 1
                elif i < len(self.tokens):
                    i += 1
                previous = "operator"
                continue
            if text == "(":
                if (
                    par == 0
                    and bra == 0
                    and brk == 0
                    and ang == 0
                    and paren_start < 0
                    and not seen_equal
                ):
                    paren_start = i
                par += 1
            elif text == ")":
                par -= 1
                if par == 0 and paren_start >= 0 and paren_end < 0:
                    paren_end = i
                    after_params = True
            elif text == "[":
                brk += 1
            elif text == "]":
                brk -= 1
            elif text == "{":
                if after_params and par == 0:
                    # Inline function body.
                    end = self.skip_balanced(i)
                    return "function", end, paren_start, paren_end, i - 1
                bra += 1
            elif text == "}":
                bra -= 1
            elif text == "<":
                if ang or previous in {"::", ">", "const"} or (
                    previous
                    and (IDENT_RE.fullmatch(previous) or previous in {">", ")"})
                    and previous not in TYPE_KEYWORDS - {"int"}
                ):
                    ang += 1
            elif text == ">":
                if ang:
                    ang -= 1
            elif text == "=" and par == 0 and bra == 0 and brk == 0 and ang == 0 and not after_params:
                seen_equal = True
            elif text == ";" and par == 0 and bra == 0 and brk == 0 and ang == 0:
                if after_params and paren_start >= 0:
                    return "function", i, paren_start, paren_end, i - 1
                return "field", i, paren_start, paren_end, i - 1
            elif text == "=" and after_params and par == 0:
                # Pure virtual / = default / = delete.
                j = i + 1
                while j < len(self.tokens) and self.tokens[j].text not in {";", "{"}:
                    j += 1
                if j < len(self.tokens) and self.tokens[j].text == ";":
                    return "function", j, paren_start, paren_end, j - 1
                i = j
                continue
            previous = text
            i += 1
        return "field", len(self.tokens) - 1, paren_start, paren_end, len(self.tokens) - 1

    def skip_balanced(self, index: int) -> int:
        """Given the index of a ``{``, return the index just past its ``}``."""
        depth = 0
        i = index
        while i < len(self.tokens):
            text = self.tokens[i].text
            if text == "{":
                depth += 1
            elif text == "}":
                depth -= 1
                if depth == 0:
                    i += 1
                    if i < len(self.tokens) and self.tokens[i].text == ";":
                        return i + 1
                    return i
            i += 1
        return i

    def parse_declaration(
        self,
        container: Declaration | None,
        friend: bool = False,
        access: str = "public",
        force_template: str = "",
    ) -> None:
        start = self.i
        kind, end, paren_start, paren_end, sig_end = self.scan_declaration(start)
        line = self.tokens[start].line
        end_line = self.tokens[end].line
        doc = self.doc_for(line, end_line)

        # Declaration text without the trailing semicolon/body.
        decl_text = self.source_slice(start, sig_end)
        if force_template:
            decl_text = f"{force_template} {decl_text}"

        if kind == "function":
            member = self.build_function(
                start, paren_start, paren_end, sig_end, decl_text, line, doc,
                friend=friend, access=access, template=force_template,
            )
        else:
            # Field or constant declaration, possibly with several declarators.
            members = self.build_fields(
                start, sig_end, line, doc, access=access, container=container,
            )
            if container is not None and access == "public" and not friend:
                container.members.extend(members)
            elif container is None:
                for member in members:
                    declaration = Declaration(
                        kind="constant" if member.kind == "constant" else "alias",
                        name=member.name,
                        line=member.line,
                        file=self.rel_path,
                        namespace=list(self.namespace),
                        doc=member.doc,
                        declaration=member.signature,
                        value=member.default,
                        access=access,
                    )
                    self.publish(declaration, None)
            self.i = end + 1 if end < len(self.tokens) and self.tokens[end].text == ";" else end
            return

        if container is not None:
            if access == "public":
                self.attach_member(container, member)
        else:
            declaration = Declaration(
                kind="function",
                name=member.name,
                line=line,
                file=self.rel_path,
                namespace=list(self.namespace),
                doc=doc,
                signature=member.signature,
                declaration=decl_text,
                return_type=member.return_type,
                params=member.params,
                qualifiers=member.qualifiers,
                modifiers=member.modifiers,
                template=force_template,
                access=access,
            )
            self.publish(declaration, None)

        self.i = end + 1 if end < len(self.tokens) and self.tokens[end].text == ";" else end

    def build_function(
        self,
        start: int,
        paren_start: int,
        paren_end: int,
        sig_end: int,
        decl_text: str,
        line: int,
        doc: str,
        friend: bool,
        access: str,
        template: str,
    ) -> Member:
        modifiers = ""
        index = start
        while index < paren_start and self.tokens[index].text in MODIFIERS:
            modifiers += self.tokens[index].text + " "
            index += 1
        virtual = "virtual" in modifiers
        static = "static" in modifiers
        explicit = "explicit" in modifiers

        # Find the function name. Operator names (including 'operator bool',
        # 'operator[]' and 'operator=') start at the 'operator' token.
        operator_start = -1
        for probe in range(paren_start - 1, start - 1, -1):
            if self.tokens[probe].text == "operator":
                operator_start = probe
                break
            if self.tokens[probe].text in {";", "}", "{"}:
                break
        if operator_start >= 0:
            name = self.source_slice(operator_start, paren_start - 1)
            return_start = operator_start
        else:
            name_start = paren_start - 1
            name = self.tokens[name_start].text
            if self.tokens[name_start].text == "~":
                name = "~" + self.tokens[name_start + 1].text
                name_start += 1
            if name_start > start and self.tokens[name_start - 1].text == "~":
                name = "~" + name
                name_start -= 1
            return_start = name_start

        # Return type is the text between the modifiers and the name.
        return_type = ""
        if return_start > index:
            return_type = self.source_slice(index, return_start - 1)
        return_type = return_type.strip()
        if not return_type and name.startswith("operator "):
            return_type = name[len("operator ") :]

        params = self.parse_parameters(paren_start + 1, paren_end - 1)
        qualifiers = ""
        if paren_end + 1 <= sig_end:
            qualifiers = self.source_slice(paren_end + 1, sig_end)
            # Drop already captured pure-virtual/default marker from qualifiers?
            # Keep '= 0' and 'const' so the signature remains faithful.

        signature = decl_text
        if friend:
            signature = "friend " + signature

        return Member(
            kind="method",
            name=name,
            line=line,
            doc=doc,
            signature=signature,
            return_type=return_type,
            params=params,
            qualifiers=qualifiers,
            modifiers=modifiers.strip(),
            template=template,
            virtual=virtual,
            static=static,
            pure="= 0" in qualifiers,
            explicit=explicit,
            access=access,
        )

    def parse_parameters(self, start: int, end: int) -> list[Parameter]:
        if start > end:
            return []
        segments: list[tuple[int, int]] = []
        segment_start = start
        par = bra = brk = ang = 0
        i = start
        previous = ""
        while i <= end:
            token = self.tokens[i]
            text = token.text
            if text == "operator":
                i += 2
                previous = "operator"
                continue
            if text == "(":
                par += 1
            elif text == ")":
                par -= 1
            elif text == "[":
                brk += 1
            elif text == "]":
                brk -= 1
            elif text == "{":
                bra += 1
            elif text == "}":
                bra -= 1
            elif text == "<":
                if ang or previous and (IDENT_RE.fullmatch(previous) or previous in {">", "::"}):
                    ang += 1
            elif text == ">":
                if ang:
                    ang -= 1
            elif text == "," and par == 0 and bra == 0 and brk == 0 and ang == 0:
                segments.append((segment_start, i - 1))
                segment_start = i + 1
            previous = text
            i += 1
        if segment_start <= end:
            segments.append((segment_start, end))

        params: list[Parameter] = []
        for seg_start, seg_end in segments:
            if seg_start > seg_end:
                continue
            raw = self.source_slice(seg_start, seg_end)
            if raw in {"", "void"}:
                continue
            default = ""
            equals = self.find_top_level(seg_start, seg_end, "=")
            type_end = seg_end
            if equals >= 0:
                default = self.source_slice(equals + 1, seg_end)
                type_end = equals - 1
            name = ""
            type_text = self.source_slice(seg_start, type_end)
            if type_end >= seg_start:
                last = self.tokens[type_end]
                if (
                    last.kind == "ident"
                    and last.text not in TYPE_KEYWORDS
                    and last.text not in {"const", "volatile"}
                    and type_end - 1 >= seg_start
                    and self.tokens[type_end - 1].text
                    not in {"::", "const", "volatile"}
                ):
                    name = last.text
                    type_text = self.source_slice(seg_start, type_end - 1)
            params.append(Parameter(type=type_text.strip(), name=name, default=default))
        return params

    def find_top_level(self, start: int, end: int, target: str) -> int:
        par = bra = brk = ang = 0
        for i in range(start, end + 1):
            text = self.tokens[i].text
            if text in {"(", "["}:
                par += 1
            elif text in {")", "]"}:
                par -= 1
            elif text == "{":
                bra += 1
            elif text == "}":
                bra -= 1
            elif text == "<":
                ang += 1
            elif text == ">":
                ang = max(0, ang - 1)
            elif text == target and par == 0 and bra == 0 and brk == 0 and ang == 0:
                return i
        return -1

    def build_fields(
        self,
        start: int,
        sig_end: int,
        line: int,
        doc: str,
        access: str,
        container: Declaration | None,
    ) -> list[Member]:
        # Split the declaration into top-level declarators.
        segments: list[tuple[int, int]] = []
        segment_start = start
        par = bra = brk = ang = 0
        previous = ""
        for i in range(start, sig_end + 1):
            token = self.tokens[i]
            text = token.text
            if text == "operator":
                continue
            if text == "(":
                par += 1
            elif text == ")":
                par -= 1
            elif text == "[":
                brk += 1
            elif text == "]":
                brk -= 1
            elif text == "{":
                bra += 1
            elif text == "}":
                bra -= 1
            elif text == "<":
                if ang or previous and (IDENT_RE.fullmatch(previous) or previous in {">", "::"}):
                    ang += 1
            elif text == ">":
                if ang:
                    ang -= 1
            elif text == "," and par == 0 and bra == 0 and brk == 0 and ang == 0:
                segments.append((segment_start, i - 1))
                segment_start = i + 1
            previous = text
        if segment_start <= sig_end:
            segments.append((segment_start, sig_end))

        # The common type is everything before the first declarator's name.
        first_start, first_end = segments[0]
        first_name_index = self.declarator_name_index(first_start, first_end)
        if first_name_index < 0:
            return []
        common_type = self.source_slice(first_start, first_name_index - 1).strip()
        static = self.tokens[first_start].text == "static"
        constant = static or "constexpr" in {
            self.tokens[k].text for k in range(first_start, first_name_index)
        }
        if common_type.startswith("static "):
            common_type = common_type[len("static ") :]
        if common_type.startswith("constexpr "):
            common_type = common_type[len("constexpr ") :]
        if common_type.startswith("inline "):
            common_type = common_type[len("inline ") :]

        members: list[Member] = []
        for index, (seg_start, seg_end) in enumerate(segments):
            name_index = (
                first_name_index if index == 0 else self.declarator_name_index(seg_start, seg_end)
            )
            if name_index < 0:
                continue
            name = self.tokens[name_index].text
            default = ""
            if index == 0:
                eq = self.find_top_level(name_index + 1, seg_end, "=")
            else:
                eq = self.find_top_level(seg_start, seg_end, "=")
            # Braces or parentheses after the name are also initializers.
            init_start = -1
            for i in range(name_index + 1, seg_end + 1):
                if self.tokens[i].text in {"=", "{", "("}:
                    init_start = i
                    break
            if eq >= 0:
                default = self.source_slice(eq + 1, seg_end)
            elif init_start >= 0 and self.tokens[init_start].text in {"{", "("}:
                default = self.source_slice(init_start, seg_end)
            signature = self.source_slice(seg_start, seg_end)
            if index == 0:
                signature = self.source_slice(start, sig_end)
            members.append(
                Member(
                    kind="constant" if constant else "field",
                    name=name,
                    line=self.tokens[name_index].line,
                    doc=doc if index == 0 else "",
                    type=common_type,
                    default=default,
                    signature=signature,
                    access=access,
                    static=static,
                )
            )
        return members

    def declarator_name_index(self, start: int, end: int) -> int:
        par = brace = bracket = ang = 0
        previous = ""
        for i in range(start, end + 1):
            text = self.tokens[i].text
            if text == "operator":
                i += 1
                continue
            if text == "(":
                if par == 0 and brace == 0 and bracket == 0 and ang == 0:
                    return self.last_identifier(i - 1, start)
                par += 1
            elif text == ")":
                par -= 1
            elif text == "[":
                bracket += 1
            elif text == "]":
                bracket -= 1
            elif text == "{":
                if par == 0 and brace == 0 and bracket == 0 and ang == 0:
                    return self.last_identifier(i - 1, start)
                brace += 1
            elif text == "}":
                brace -= 1
            elif text == "=" and par == 0 and brace == 0 and bracket == 0 and ang == 0:
                return self.last_identifier(i - 1, start)
            elif text == "<":
                if ang or previous and (IDENT_RE.fullmatch(previous) or previous in {">", "::"}):
                    ang += 1
            elif text == ">":
                if ang:
                    ang -= 1
            previous = text
        return self.last_identifier(end, start)

    def last_identifier(self, index: int, start: int) -> int:
        for j in range(index, start - 1, -1):
            if self.tokens[j].kind == "ident" and self.tokens[j].text not in MODIFIERS:
                return j
        return -1

    def attach_member(self, container: Declaration, member: Member) -> None:
        base = member.name
        count = self._overloads.get(f"{container.key}::{base}", 0)
        if count:
            member.overload = count
        self._overloads[f"{container.key}::{base}"] = count + 1
        container.members.append(member)

    def publish(self, declaration: Declaration, container: Declaration | None) -> None:
        if container is not None:
            container.nested.append(declaration.key)
        self.declarations.append(declaration)


def parse_header(path: Path, rel_path: str) -> list[Declaration]:
    source = path.read_text(encoding="utf-8")
    parser = Parser(source, rel_path)
    declarations = parser.parse()

    # De-duplicate repeated preprocessor branches. First declaration wins; a
    # non-inline fallback later in the file must not replace the real API.
    seen: set[str] = set()
    result: list[Declaration] = []
    for declaration in declarations:
        if declaration.kind == "function":
            params = ",".join(param.type for param in declaration.params)
            key = f"function:{declaration.key}:{params}"
        else:
            key = f"{declaration.kind}:{declaration.key}"
        if key in seen:
            continue
        seen.add(key)
        result.append(declaration)
    return result
