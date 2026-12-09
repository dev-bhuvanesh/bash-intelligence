"""A small VT100/ECMA-48 screen model for the IntelliSense pty tests.

The renderer draws with relative cursor motion, so asserting on the raw
byte stream says little about what a person would see.  This model
applies the stream to a character grid - just the subset of control
sequences readline and the popup emit - so tests can ask "what is on
row 3" or "where is the cursor" instead.

Cell widths follow a simplified wcwidth: East Asian wide and fullwidth
characters take two columns, combining marks none, everything else one.
"""

import unicodedata


def char_width(ch):
    if unicodedata.combining(ch):
        return 0
    if unicodedata.east_asian_width(ch) in ("W", "F"):
        return 2
    return 1


class Screen:
    def __init__(self, rows=30, cols=100):
        self.rows = rows
        self.cols = cols
        self.grid = [[" "] * cols for _ in range(rows)]
        self.attr = [[False] * cols for _ in range(rows)]
        self.r = 0
        self.c = 0
        self.pending_wrap = False
        self.saved = (0, 0, False)
        self.scrolled = 0           # lines scrolled off the top, ever
        self.bg = False             # any non-default background (SGR 4x/48)
        self._utf8 = b""
        self._esc = None            # bytes of an escape sequence in progress
        self.unknown = []           # sequences this model does not implement

    # ---- helpers ---------------------------------------------------

    def _scroll_up(self, n=1):
        for _ in range(n):
            self.grid.pop(0)
            self.attr.pop(0)
            self.grid.append([" "] * self.cols)
            self.attr.append([False] * self.cols)
            self.scrolled += 1

    def _scroll_down(self, n=1):
        for _ in range(n):
            self.grid.pop()
            self.attr.pop()
            self.grid.insert(0, [" "] * self.cols)
            self.attr.insert(0, [False] * self.cols)

    def _linefeed(self):
        self.pending_wrap = False
        if self.r == self.rows - 1:
            self._scroll_up()
        else:
            self.r += 1

    def _clamp(self):
        self.r = max(0, min(self.rows - 1, self.r))
        self.c = max(0, min(self.cols - 1, self.c))

    def _put(self, ch):
        w = char_width(ch)
        if w == 0:
            return
        if self.pending_wrap:
            self.c = 0
            self._linefeed()
        if self.c + w > self.cols:
            self.c = 0
            self._linefeed()
        self.grid[self.r][self.c] = ch
        self.attr[self.r][self.c] = self.bg
        if w == 2 and self.c + 1 < self.cols:
            self.grid[self.r][self.c + 1] = ""
            self.attr[self.r][self.c + 1] = self.bg
        if self.c + w >= self.cols:
            self.c = self.cols - 1
            self.pending_wrap = True
        else:
            self.c += w

    def _erase(self, r, c0, c1):
        for c in range(max(0, c0), min(self.cols, c1)):
            self.grid[r][c] = " "
            self.attr[r][c] = False

    # ---- sequence handlers -----------------------------------------

    def _sgr(self, params):
        ps = params or [0]
        i = 0
        while i < len(ps):
            p = ps[i]
            if p == 0 or p == 49:
                self.bg = False
            elif 40 <= p <= 47 or 100 <= p <= 107:
                self.bg = True
            elif p == 48:
                self.bg = True
                i += 2 if (i + 1 < len(ps) and ps[i + 1] == 5) else 4
            elif p == 38:
                i += 2 if (i + 1 < len(ps) and ps[i + 1] == 5) else 4
            i += 1

    def _csi(self, body, final):
        private = body[:1] in ("?", ">", "=")
        raw = body[1:] if private else body
        try:
            params = [int(x) if x else 0 for x in raw.split(";")] if raw else []
        except ValueError:
            params = []
        n = (params[0] if params and params[0] else 1)
        if private:
            return                      # modes: bracketed paste, keypad, ...
        self.pending_wrap = False if final not in "m" else self.pending_wrap
        if final == "A":
            self.r -= n
        elif final == "B":
            self.r += n
        elif final == "C":
            self.c += n
        elif final == "D":
            self.c -= n
        elif final in "Hf":
            row = params[0] if len(params) > 0 and params[0] else 1
            col = params[1] if len(params) > 1 and params[1] else 1
            self.r, self.c = row - 1, col - 1
        elif final == "G":
            self.c = n - 1
        elif final == "d":
            self.r = n - 1
        elif final == "J":
            mode = params[0] if params else 0
            if mode == 0:
                self._erase(self.r, self.c, self.cols)
                for r in range(self.r + 1, self.rows):
                    self._erase(r, 0, self.cols)
            elif mode == 1:
                self._erase(self.r, 0, self.c + 1)
                for r in range(0, self.r):
                    self._erase(r, 0, self.cols)
            else:
                for r in range(self.rows):
                    self._erase(r, 0, self.cols)
        elif final == "K":
            mode = params[0] if params else 0
            if mode == 0:
                self._erase(self.r, self.c, self.cols)
            elif mode == 1:
                self._erase(self.r, 0, self.c + 1)
            else:
                self._erase(self.r, 0, self.cols)
        elif final == "m":
            self._sgr(params)
            return
        elif final == "S":
            self._scroll_up(n)
        elif final == "T":
            self._scroll_down(n)
        elif final == "P":
            row = self.grid[self.r]
            del row[self.c:self.c + n]
            row.extend([" "] * (self.cols - len(row)))
            arow = self.attr[self.r]
            del arow[self.c:self.c + n]
            arow.extend([False] * (self.cols - len(arow)))
        elif final == "@":
            row = self.grid[self.r]
            for _ in range(n):
                row.insert(self.c, " ")
            del row[self.cols:]
            arow = self.attr[self.r]
            for _ in range(n):
                arow.insert(self.c, False)
            del arow[self.cols:]
        elif final == "X":
            self._erase(self.r, self.c, self.c + n)
        elif final in "nrlh":
            pass
        else:
            self.unknown.append("CSI " + body + final)
        self._clamp()

    def _escape(self, seq):
        """SEQ is the text after ESC.  Returns True when it is complete."""
        if not seq:
            return False
        first = seq[0]
        if first == "[":
            if len(seq) < 2:
                return False
            last = seq[-1]
            if "\x40" <= last <= "\x7e" and len(seq) >= 2:
                self._csi(seq[1:-1], last)
                return True
            return False
        if first in "()":
            return len(seq) >= 2
        if first == "]":                # OSC: up to BEL or ST
            return seq.endswith("\x07") or seq.endswith("\x1b\\")
        if first == "7":
            self.saved = (self.r, self.c, self.pending_wrap)
        elif first == "8":
            self.r, self.c, self.pending_wrap = self.saved
        elif first == "D":
            self._linefeed()
        elif first == "M":
            self.pending_wrap = False
            if self.r == 0:
                self._scroll_down()
            else:
                self.r -= 1
        elif first == "E":
            self.c = 0
            self._linefeed()
        elif first in "=>":
            pass
        else:
            self.unknown.append("ESC " + first)
        return True

    # ---- public ----------------------------------------------------

    def feed(self, data):
        text = (self._utf8 + data).decode("utf-8", errors="replace") \
            if not self._utf8_incomplete(self._utf8 + data) else None
        if text is None:
            buf = self._utf8 + data
            cut = self._utf8_cut(buf)
            self._utf8 = buf[cut:]
            text = buf[:cut].decode("utf-8", errors="replace")
        else:
            self._utf8 = b""
        for ch in text:
            if self._esc is not None:
                self._esc += ch
                if ch == "\x1b" and self._esc != "\x1b" and not self._esc.startswith("]"):
                    self._esc = ""      # a new ESC restarts the sequence
                    continue
                if self._escape(self._esc):
                    self._esc = None
                continue
            if ch == "\x1b":
                self._esc = ""
            elif ch == "\r":
                self.c = 0
                self.pending_wrap = False
            elif ch == "\n":
                self._linefeed()
            elif ch == "\b":
                if self.pending_wrap:
                    self.pending_wrap = False
                else:
                    self.c = max(0, self.c - 1)
            elif ch == "\t":
                self.c = min(self.cols - 1, (self.c // 8 + 1) * 8)
            elif ch in "\x07\x00":
                pass
            elif ord(ch) < 0x20:
                pass
            else:
                self._put(ch)

    @staticmethod
    def _utf8_cut(buf):
        """Length of BUF up to the last complete UTF-8 character."""
        i = len(buf)
        k = 0
        while i > 0 and k < 4:
            b = buf[i - 1]
            if b & 0xC0 == 0x80:
                i -= 1
                k += 1
                continue
            if b & 0x80 == 0:
                return len(buf)
            need = 2 if b & 0xE0 == 0xC0 else 3 if b & 0xF0 == 0xE0 else 4
            return len(buf) if k + 1 >= need else i - 1
        return len(buf)

    def _utf8_incomplete(self, buf):
        return self._utf8_cut(buf) != len(buf)

    def line(self, r):
        return "".join(self.grid[r]).rstrip()

    def lines(self):
        return [self.line(r) for r in range(self.rows)]

    def shaded(self, r):
        """Number of cells on row R drawn with a background colour."""
        return sum(1 for a in self.attr[r] if a)

    def find(self, text):
        """Row of the first line containing TEXT, or -1."""
        for r in range(self.rows):
            if text in self.line(r):
                return r
        return -1

    def dump(self):
        out = []
        for r in range(self.rows):
            mark = ">" if r == self.r else " "
            out.append("%s%2d|%s" % (mark, r, self.line(r)))
        return "\n".join(out)
