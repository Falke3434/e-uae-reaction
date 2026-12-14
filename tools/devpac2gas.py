#!/usr/bin/env python3
# ================================================================
# devpac2gas.py  -  translate Devpac/vasm style 68k assembler source
#                   into GNU as syntax (m68k-linux-gnu-as)
#
#     python3 tools/devpac2gas.py <source.asm> <output.S> [-I dir]...
#
# Used to build the UAESND AHI driver (amiga/ahi/) without vasm. Covers
# what that source and the Amiga include files need: EQU/=/SET, IFD/IFND/
# IFEQ/IFNE/IFC/IFNC/ELSE/ENDC, MACRO/ENDM with \1..\9, the exec/types.i
# structure macros (STRUCTURE, ULONG, ..., STRUCT, LABEL), BITDEF,
# INITBYTE/INITWORD/INITLONG, dc/ds/cnop/even, local labels (.name),
# $hex, %binary and 'ABCD' constants, * as the location counter.
#
# Constants are evaluated here (needed for conditions and structure
# offsets); expressions that depend on code addresses are left to the
# assembler. Undefined symbols are reported by the build (mkahi.py).
# ================================================================

import os
import re
import sys

TYPE_SIZES = {
    "BYTE": 1, "UBYTE": 1, "CHAR": 1,
    "WORD": 2, "UWORD": 2, "SHORT": 2, "USHORT": 2, "BOOL": 2, "RPTR": 2,
    "LONG": 4, "ULONG": 4, "APTR": 4, "CPTR": 4, "BPTR": 4, "FPTR": 4,
    "FLOAT": 4, "Fixed": 4, "sposition": 4, "FIXED": 4,
    "DOUBLE": 8,
}

IDENT = r"[A-Za-z_][A-Za-z0-9_]*"


class Error(Exception):
    pass


class Translator:
    def __init__(self, incdirs):
        self.incdirs = incdirs
        self.syms = {}          # constants known here
        self.macros = {}
        self.out = []
        self.soffset = 0
        self.lastglobal = "start"
        self.macro_counter = 0
        self.included = set()

    # ---------------- expressions ----------------

    def conv_number(self, tok):
        return tok

    def translate_expr(self, e):
        """Devpac expression -> GAS expression (text)."""
        res = []
        i = 0
        prev_operand = False
        while i < len(e):
            c = e[i]
            if c == "$":
                m = re.match(r"\$([0-9A-Fa-f]+)", e[i:])
                res.append("0x" + m.group(1))
                i += len(m.group(0))
                prev_operand = True
            elif c == "%" and i + 1 < len(e) and e[i + 1] in "01" and not prev_operand:
                m = re.match(r"%([01]+)", e[i:])
                res.append("0b" + m.group(1))
                i += len(m.group(0))
                prev_operand = True
            elif c == "'" or c == '"':
                j = e.index(c, i + 1)
                s = e[i + 1:j]
                if len(s) > 4:
                    raise Error("string in expression: " + e)
                v = 0
                for ch in s:
                    v = (v << 8) | ord(ch)
                res.append(str(v))
                i = j + 1
                prev_operand = True
            elif c == "*" and not prev_operand:
                res.append(".")
                i += 1
                prev_operand = True
            elif c == "." and not prev_operand and i + 1 < len(e) and re.match(r"[A-Za-z_]", e[i + 1]):
                m = re.match(r"\.(" + IDENT + ")", e[i:])
                res.append(self.local_name(m.group(1)))
                i += len(m.group(0))
                prev_operand = True
            elif re.match(r"[A-Za-z_0-9]", c):
                m = re.match(r"[A-Za-z_0-9]+(\.[A-Za-z])?", e[i:])
                tok = m.group(0)
                res.append(tok)
                i += len(tok)
                prev_operand = True
            elif c == "~":
                res.append("~")
                i += 1
                prev_operand = False
            elif c in " \t":
                res.append(c)
                i += 1
            elif c == ")":
                res.append(c)
                i += 1
                prev_operand = True
            else:
                res.append(c)
                i += 1
                prev_operand = False
        return "".join(res)

    def eval_expr(self, e):
        """numeric value of a Devpac expression, or None (unknown symbols)."""
        t = self.translate_expr(e)
        if re.search(r"(^|[^A-Za-z0-9_])\.([^A-Za-z0-9_]|$)", t):
            return None             # location counter
        def sym(m):
            name = m.group(0)
            if re.match(r"^0[xb]", name) or name[0].isdigit():
                return name
            if name in self.syms:
                return "(%d)" % self.syms[name]
            raise KeyError(name)
        try:
            py = re.sub(r"[A-Za-z_0-9]+", sym, t)
        except KeyError:
            return None
        py = py.replace("~", " ~")
        py = re.sub(r"(?<![<>])/(?!/)", "//", py)
        try:
            v = eval(py, {"__builtins__": {}}, {})
        except Exception:
            return None
        return int(v)

    def local_name(self, name):
        return "L_%s__%s" % (self.lastglobal, name)

    # ---------------- output ----------------

    def emit(self, s):
        self.out.append(s)

    def set_soffset(self, v):
        self.soffset = v
        self.syms["SOFFSET"] = v

    def set_sym(self, name, expr_text):
        v = self.eval_expr(expr_text)
        if name.upper() == "SOFFSET":
            if v is None:
                raise Error("SOFFSET not constant: " + expr_text)
            self.set_soffset(v)
            return
        if v is not None:
            self.syms[name] = v
            self.emit("\t.set\t%s, %d" % (name, v))
        else:
            self.emit("\t.set\t%s, %s" % (name, self.checked(self.translate_expr(expr_text), expr_text)))

    def set_value(self, name, v):
        self.syms[name] = v
        self.emit("\t.set\t%s, %d" % (name, v))

    # ---------------- parsing ----------------

    @staticmethod
    def strip_comment(line):
        out = []
        q = None
        for i, c in enumerate(line):
            if q:
                out.append(c)
                if c == q:
                    q = None
            elif c in "\"'":
                q = c
                out.append(c)
            elif c == ";":
                break
            else:
                out.append(c)
        return "".join(out).rstrip()

    @staticmethod
    def operand_field(s):
        # blanks next to a comma belong to the operand list ("dc.b 1, 2")
        q = None
        for i, c in enumerate(s):
            if q:
                if c == q:
                    q = None
            elif c in "\"'":
                q = c
            elif c in " \t":
                before = s[:i].rstrip()
                after = s[i:].lstrip()
                if before.endswith(",") or after.startswith(","):
                    continue
                return s[:i]
        return s

    @staticmethod
    def split_args(s):
        args = []
        cur = []
        q = None
        depth = 0
        for c in s:
            if q:
                cur.append(c)
                if c == q:
                    q = None
            elif c in "\"'":
                q = c
                cur.append(c)
            elif c == "(":
                depth += 1
                cur.append(c)
            elif c == ")":
                depth -= 1
                cur.append(c)
            elif c == "," and depth == 0:
                args.append("".join(cur).strip())
                cur = []
            else:
                cur.append(c)
        if cur or args:
            args.append("".join(cur).strip())
        return args

    def find_include(self, name):
        name = name.strip().strip("'\"")
        for d in self.incdirs:
            p = os.path.join(d, name)
            if os.path.isfile(p):
                return p
        raise Error("include not found: " + name)

    def process_file(self, path):
        with open(path, "rb") as f:
            text = f.read().decode("latin-1")
        lines = text.replace("\r", "").split("\n")
        self.process_lines(lines, path)

    def process_lines(self, lines, where):
        cond = []                     # stack of (active, taken)
        macro_name = None
        macro_body = None
        for lineno, raw in enumerate(lines, 1):
            line = raw.rstrip()
            if line.startswith("*"):
                continue
            code = self.strip_comment(line)
            if not code.strip():
                continue
            # label / opcode / operands
            m = re.match(r"^(\S+)?\s*(\S+)?\s*(.*)$", code)
            if code[0] in " \t":
                label = None
                parts = code.strip().split(None, 1)
                op = parts[0]
                operands = parts[1].strip() if len(parts) > 1 else ""
            else:
                parts = code.split(None, 2)
                label = parts[0].rstrip(":")
                op = parts[1] if len(parts) > 1 else ""
                operands = parts[2].strip() if len(parts) > 2 else ""
                if op == "=":
                    op = "EQU"
            # the operand field ends at the first blank outside quotes;
            # the rest of the line is a comment
            operands = self.operand_field(operands)
            opu = op.upper()

            # macro recording
            if macro_body is not None:
                if opu == "ENDM":
                    self.macros[macro_name.upper()] = macro_body
                    macro_body = None
                else:
                    macro_body.append(raw)
                continue

            # conditionals
            active = all(c[0] for c in cond)
            if opu in ("IFD", "IFND", "IFEQ", "IFNE", "IFGT", "IFGE", "IFLT", "IFLE", "IFC", "IFNC"):
                if not active:
                    cond.append((False, True))
                    continue
                if opu in ("IFD", "IFND"):
                    name = operands.split()[0]
                    r = name in self.syms or name in self.macros
                    if opu == "IFND":
                        r = not r
                elif opu in ("IFC", "IFNC"):
                    a = self.split_args(operands)
                    r = a[0].strip("'\"") == (a[1].strip("'\"") if len(a) > 1 else "")
                    if opu == "IFNC":
                        r = not r
                else:
                    v = self.eval_expr(operands)
                    if v is None:
                        raise Error("%s:%d: cannot evaluate condition %s" % (where, lineno, operands))
                    r = {"IFEQ": v == 0, "IFNE": v != 0, "IFGT": v > 0,
                         "IFGE": v >= 0, "IFLT": v < 0, "IFLE": v <= 0}[opu]
                cond.append((r, r))
                continue
            if opu == "ELSE":
                a, taken = cond.pop()
                outer = all(c[0] for c in cond)
                cond.append((outer and not taken, True))
                continue
            if opu in ("ENDC", "ENDIF"):
                cond.pop()
                continue
            if not active:
                continue

            if opu == "MACRO":
                macro_name = label
                macro_body = []
                continue

            # labels
            if label:
                if opu in ("EQU", "SET"):
                    self.set_sym(label, operands)
                    continue
                if label.startswith("."):
                    self.emit(self.local_name(label[1:]) + ":")
                else:
                    self.lastglobal = label
                    self.emit(label + ":")

            if not op:
                continue
            self.statement(op, operands, where, lineno)

        if cond:
            raise Error(where + ": IF without ENDC")

    def expand_macro(self, name, operands):
        body = self.macros[name.upper()]
        args = self.split_args(operands) if operands else []
        self.macro_counter += 1
        out = []
        for l in body:
            def rep(m):
                k = m.group(1)
                if k == "@":
                    return "_%d" % self.macro_counter
                n = int(k)
                return args[n - 1] if n - 1 < len(args) else ""
            out.append(re.sub(r"\\([0-9@])", rep, l))
        self.process_lines(out, "macro " + name)

    def dc(self, size, operands):
        items = self.split_args(operands)
        if size == "B":
            vals = []
            for it in items:
                if it and it[0] in "\"'" and it[-1] == it[0] and (len(it) > 3 or it[0] == '"'):
                    vals.extend(str(ord(c)) for c in it[1:-1])
                else:
                    vals.append(self.value_text(it))
            for i in range(0, len(vals), 16):
                self.emit("\t.byte\t" + ", ".join(vals[i:i + 16]))
        else:
            d = {"W": ".word", "L": ".long"}[size]
            self.emit("\t%s\t%s" % (d, ", ".join(self.value_text(it) for it in items)))

    def statement(self, op, operands, where, lineno):
        opu = op.upper()
        base, _, size = opu.partition(".")
        if opu in ("INCDIR", "SECTION", "OPT", "MACHINE", "MC68020", "XDEF", "XREF", "IDNT", "END"):
            return
        if opu == "INCLUDE":
            p = self.find_include(operands)
            self.process_file(p)
            return
        if base.upper() in self.macros and opu not in ("DC", "DS"):
            self.expand_macro(base, operands)
            return
        if opu == "STRUCTURE":
            a = self.split_args(operands)
            self.set_value(a[0], 0)
            v = self.eval_expr(a[1])
            if v is None:
                raise Error("%s:%d: STRUCTURE offset unknown: %s" % (where, lineno, a[1]))
            self.set_soffset(v)
            return
        if op in TYPE_SIZES or opu in TYPE_SIZES:
            sz = TYPE_SIZES.get(op, TYPE_SIZES.get(opu))
            self.set_value(operands.split(",")[0].strip(), self.soffset)
            self.set_soffset(self.soffset + sz)
            return
        if opu == "STRUCT":
            a = self.split_args(operands)
            v = self.eval_expr(a[1])
            if v is None:
                raise Error("%s:%d: STRUCT size unknown: %s" % (where, lineno, a[1]))
            self.set_value(a[0], self.soffset)
            self.set_soffset(self.soffset + v)
            return
        if opu == "LABEL":
            self.set_value(operands.strip(), self.soffset)
            return
        if opu == "ALIGNWORD":
            self.set_soffset((self.soffset + 1) & ~1)
            return
        if opu == "ALIGNLONG":
            self.set_soffset((self.soffset + 3) & ~3)
            return
        if opu == "BITDEF":
            a = self.split_args(operands)
            v = self.eval_expr(a[2])
            self.set_value("%sB_%s" % (a[0], a[1]), v)
            self.set_value("%sF_%s" % (a[0], a[1]), 1 << v)
            return
        if opu == "INITBYTE":
            a = self.split_args(operands)
            self.emit("\t.byte\t0xe0, 0")
            self.emit("\t.word\t" + self.value_text(a[0]))
            self.emit("\t.byte\t%s, 0" % self.value_text(a[1]))
            return
        if opu == "INITWORD":
            a = self.split_args(operands)
            self.emit("\t.byte\t0xd0, 0")
            self.emit("\t.word\t" + self.value_text(a[0]))
            self.emit("\t.word\t" + self.value_text(a[1]))
            return
        if opu == "INITLONG":
            a = self.split_args(operands)
            self.emit("\t.byte\t0xc0, 0")
            self.emit("\t.word\t" + self.value_text(a[0]))
            self.emit("\t.long\t" + self.value_text(a[1]))
            return
        if base == "DC":
            self.dc(size or "W", operands)
            return
        if base == "DS":
            a = self.split_args(operands)
            n = {"B": 1, "W": 2, "L": 4}[size or "W"]
            self.emit("\t.space\t(%s)*%d, 0" % (self.translate_expr(a[0]), n))
            return
        if opu == "CNOP":
            a = self.split_args(operands)
            if self.eval_expr(a[0]) != 0:
                raise Error("cnop with offset")
            self.emit("\t.balign\t%d, 0" % self.eval_expr(a[1]))
            return
        if opu == "EVEN":
            self.emit("\t.balign\t2, 0")
            return
        # an instruction: operands as expressions (registers pass through)
        ops = self.split_args(operands) if operands else []
        self.emit("\t%s\t%s" % (op, ",".join(self.translate_operand(o) for o in ops)))

    def translate_operand(self, o):
        # register lists and plain registers pass unchanged
        if re.match(r"^([dDaA][0-7]|sp|SP|pc|PC)([-/]([dDaA][0-7]))*$", o):
            return o
        if o.startswith("#"):
            v = self.eval_expr(o[1:])
            if v is not None:
                return "#%d" % v
        return self.checked(self.translate_expr(o), o)

    @staticmethod
    def checked(t, orig):
        # '|' starts a comment in GNU as for the 68k: constant expressions
        # with OR are folded, anything else is an error
        if "|" in t:
            raise Error("cannot fold expression with '|': " + orig)
        return t

    def value_text(self, e):
        v = self.eval_expr(e)
        if v is not None:
            return str(v)
        return self.checked(self.translate_expr(e), e)


def main():
    args = sys.argv[1:]
    incdirs = []
    files = []
    i = 0
    while i < len(args):
        if args[i] == "-I":
            incdirs.append(args[i + 1])
            i += 2
        else:
            files.append(args[i])
            i += 1
    if len(files) != 2:
        sys.exit("usage: devpac2gas.py source.asm output.S [-I dir]...")
    t = Translator(incdirs)
    try:
        t.process_file(files[0])
    except Error as e:
        sys.exit("devpac2gas: " + str(e))
    with open(files[1], "w", newline="\n") as f:
        f.write("\t.text\n")
        f.write("\n".join(t.out))
        f.write("\n")


if __name__ == "__main__":
    main()
