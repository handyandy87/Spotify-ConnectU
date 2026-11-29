// A QR encoder: byte mode, error correction level M, versions 1 to 10 (ISO 18004). encode(text)
// answers {version, size, mask, modules}, with modules as rows of 0 and 1, or null when the text
// doesn't fit version 10. window.biscottiQr, also window.connectQr, is what the pages and tests
// use.
(function (global) {
    "use strict";
    // Per version at level M: data codewords, error correction codewords in each block, and the
    // blocks as [count, data codewords in each].
    var BLOCKS = [null,
        [16, 10, [[1, 16]]], [28, 16, [[1, 28]]], [44, 26, [[1, 44]]], [64, 18, [[2, 32]]], [86, 24, [[2, 43]]],
        [108, 16, [[4, 27]]], [124, 18, [[4, 31]]], [154, 22, [[2, 38], [2, 39]]], [182, 22, [[3, 36], [2, 37]]],
        [216, 26, [[4, 43], [1, 44]]]
    ];
    var ALIGN = [null, [], [6, 18], [6, 22], [6, 26], [6, 30], [6, 34], [6, 22, 38], [6, 24, 42], [6, 26, 46], [6, 28, 50]];
    var REMAINDER_BITS = [0, 0, 7, 7, 7, 7, 7, 0, 0, 0, 0];
    var MAX_VERSION = 10;

    // GF(256) with the polynomial 0x11d.
    var EXP = [], LOG = [];
    (function () {
        var x = 1, i;
        for (i = 0; i < 255; i++) {
            EXP[i] = x;
            LOG[x] = i;
            x <<= 1;
            if (x & 256)
                x ^= 0x11d;
        }
        for (i = 255; i < 512; i++)
            EXP[i] = EXP[i - 255];
    })();
    function gmul(a, b) { return a && b ? EXP[LOG[a] + LOG[b]] : 0; }
    // The generator polynomial of degree n, highest power first, with the leading 1.
    function generator(n) {
        var g = [1];
        for (var i = 0; i < n; i++) {
            var next = [], j;
            for (j = 0; j <= g.length; j++)
                next[j] = 0;
            for (j = 0; j < g.length; j++) {
                next[j] ^= g[j];
                next[j + 1] ^= gmul(g[j], EXP[i]);
            }
            g = next;
        }
        return g;
    }
    // The n error correction codewords for the data: the remainder of data * x^n over the generator.
    function rs(data, n) {
        var g = generator(n), rem = [], i, j;
        for (i = 0; i < n; i++)
            rem[i] = 0;
        for (i = 0; i < data.length; i++) {
            var f = data[i] ^ rem.shift();
            rem.push(0);
            for (j = 0; j < n; j++)
                rem[j] ^= gmul(g[j + 1], f);
        }
        return rem;
    }

    function utf8(text) {
        var s = unescape(encodeURIComponent(String(text))), out = [];
        for (var i = 0; i < s.length; i++)
            out.push(s.charCodeAt(i));
        return out;
    }
    function bitsOf(value, count, into) {
        for (var i = count - 1; i >= 0; i--)
            into.push((value >>> i) & 1);
    }
    function pickVersion(length) {
        for (var v = 1; v <= MAX_VERSION; v++)
            if (4 + (v < 10 ? 8 : 16) + 8 * length <= 8 * BLOCKS[v][0])
                return v;
        return 0;
    }
    // The data codewords for bytes in version v: mode, count, the bytes, the terminator and the
    // padding bytes 0xEC and 0x11.
    function dataWords(bytes, v) {
        var bits = [], i;
        bitsOf(4, 4, bits);
        bitsOf(bytes.length, v < 10 ? 8 : 16, bits);
        for (i = 0; i < bytes.length; i++)
            bitsOf(bytes[i], 8, bits);
        var room = 8 * BLOCKS[v][0];
        for (i = 0; i < 4 && bits.length < room; i++)
            bits.push(0);
        while (bits.length % 8)
            bits.push(0);
        var words = [];
        for (i = 0; i < bits.length; i += 8) {
            var w = 0;
            for (var k = 0; k < 8; k++)
                w = (w << 1) | bits[i + k];
            words.push(w);
        }
        for (i = 0; words.length < BLOCKS[v][0]; i++)
            words.push(i % 2 ? 0x11 : 0xEC);
        return words;
    }
    // Splits the data into blocks, adds each block's error correction and interleaves them all.
    function codewords(bytes, v) {
        var data = dataWords(bytes, v), info = BLOCKS[v], blocks = [], at = 0, g, b;
        for (g = 0; g < info[2].length; g++)
            for (b = 0; b < info[2][g][0]; b++) {
                var part = data.slice(at, at + info[2][g][1]);
                at += info[2][g][1];
                blocks.push({ data: part, ec: rs(part, info[1]) });
            }
        var out = [], longest = info[2][info[2].length - 1][1], i;
        for (i = 0; i < longest; i++)
            for (b = 0; b < blocks.length; b++)
                if (i < blocks[b].data.length)
                    out.push(blocks[b].data[i]);
        for (i = 0; i < info[1]; i++)
            for (b = 0; b < blocks.length; b++)
                out.push(blocks[b].ec[i]);
        return { data: data, blocks: blocks, all: out };
    }

    // The 15 format bits for level M and a mask: 2 bits of level (M is 00), 3 of mask, the BCH(15,5)
    // remainder and the fixed pattern 101010000010010.
    function formatBits(mask) {
        var rem = mask;
        for (var i = 0; i < 10; i++)
            rem = (rem << 1) ^ ((rem >>> 9) * 0x537);
        return ((mask << 10) | rem) ^ 0x5412;
    }
    // The 18 version bits, from version 7: 6 bits and the BCH(18,6) remainder.
    function versionBits(v) {
        var rem = v;
        for (var i = 0; i < 12; i++)
            rem = (rem << 1) ^ ((rem >>> 11) * 0x1F25);
        return (v << 12) | rem;
    }

    function Matrix(v) {
        this.size = 17 + 4 * v;
        this.dark = [];
        this.fixed = [];
        for (var y = 0; y < this.size; y++) {
            this.dark.push([]);
            this.fixed.push([]);
            for (var x = 0; x < this.size; x++) {
                this.dark[y].push(0);
                this.fixed[y].push(false);
            }
        }
    }
    Matrix.prototype.set = function (x, y, on) {
        this.dark[y][x] = on ? 1 : 0;
        this.fixed[y][x] = true;
    };
    Matrix.prototype.finder = function (cx, cy) {
        for (var dy = -4; dy <= 4; dy++)
            for (var dx = -4; dx <= 4; dx++) {
                var x = cx + dx, y = cy + dy, d = Math.max(Math.abs(dx), Math.abs(dy));
                if (x >= 0 && x < this.size && y >= 0 && y < this.size)
                    this.set(x, y, d != 2 && d != 4);
            }
    };
    Matrix.prototype.align = function (cx, cy) {
        for (var dy = -2; dy <= 2; dy++)
            for (var dx = -2; dx <= 2; dx++)
                this.set(cx + dx, cy + dy, Math.max(Math.abs(dx), Math.abs(dy)) != 1);
    };
    Matrix.prototype.format = function (mask) {
        var bits = formatBits(mask), n = this.size, i;
        function bit(k) { return (bits >>> k) & 1; }
        for (i = 0; i <= 5; i++)
            this.set(8, i, bit(i));
        this.set(8, 7, bit(6));
        this.set(8, 8, bit(7));
        this.set(7, 8, bit(8));
        for (i = 9; i < 15; i++)
            this.set(14 - i, 8, bit(i));
        for (i = 0; i < 8; i++)
            this.set(n - 1 - i, 8, bit(i));
        for (i = 8; i < 15; i++)
            this.set(8, n - 15 + i, bit(i));
        this.set(8, n - 8, 1);
    };
    Matrix.prototype.version = function (v) {
        var bits = versionBits(v), n = this.size;
        for (var i = 0; i < 18; i++) {
            var on = (bits >>> i) & 1, a = n - 11 + i % 3, b = Math.floor(i / 3);
            this.set(a, b, on);
            this.set(b, a, on);
        }
    };
    Matrix.prototype.patterns = function (v) {
        var n = this.size, i, j;
        for (i = 0; i < n; i++) {
            this.set(6, i, i % 2 == 0);
            this.set(i, 6, i % 2 == 0);
        }
        this.finder(3, 3);
        this.finder(n - 4, 3);
        this.finder(3, n - 4);
        var a = ALIGN[v];
        for (i = 0; i < a.length; i++)
            for (j = 0; j < a.length; j++)
                if (!((i == 0 && j == 0) || (i == 0 && j == a.length - 1) || (i == a.length - 1 && j == 0)))
                    this.align(a[i], a[j]);
        this.format(0);
        if (v >= 7)
            this.version(v);
    };
    // The bits go in two-column strips from the lower right, up and then down, skipping column 6.
    Matrix.prototype.place = function (words, v) {
        var bits = [], i, n = this.size;
        for (i = 0; i < words.length; i++)
            bitsOf(words[i], 8, bits);
        i = 0;
        for (var right = n - 1; right >= 1; right -= 2) {
            if (right == 6)
                right = 5;
            for (var vert = 0; vert < n; vert++)
                for (var j = 0; j < 2; j++) {
                    var x = right - j, up = ((right + 1) & 2) == 0, y = up ? n - 1 - vert : vert;
                    if (!this.fixed[y][x] && i < bits.length)
                        this.dark[y][x] = bits[i++];
                }
        }
    };
    function masked(mask, x, y) {
        if (mask == 0) return (x + y) % 2 == 0;
        if (mask == 1) return y % 2 == 0;
        if (mask == 2) return x % 3 == 0;
        if (mask == 3) return (x + y) % 3 == 0;
        if (mask == 4) return (Math.floor(x / 3) + Math.floor(y / 2)) % 2 == 0;
        if (mask == 5) return x * y % 2 + x * y % 3 == 0;
        if (mask == 6) return (x * y % 2 + x * y % 3) % 2 == 0;
        return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
    Matrix.prototype.mask = function (mask) {
        for (var y = 0; y < this.size; y++)
            for (var x = 0; x < this.size; x++)
                if (!this.fixed[y][x] && masked(mask, x, y))
                    this.dark[y][x] ^= 1;
    };
    // The four penalty rules: runs of five or more (3 + the excess), 2 by 2 blocks (3 each), the
    // finder-like 1:1:3:1:1 pattern with four light modules on a side (40 each), and the balance of
    // dark and light (10 for each 5% from 50%).
    Matrix.prototype.penalty = function () {
        var n = this.size, d = this.dark, total = 0, x, y, line, k, dark = 0;
        for (y = 0; y < n; y++)
            for (x = 0; x < n; x++) {
                dark += d[y][x];
                if (x + 1 < n && y + 1 < n && d[y][x] == d[y][x + 1] && d[y][x] == d[y + 1][x] && d[y][x] == d[y + 1][x + 1])
                    total += 3;
            }
        var A = [1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0], B = [0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1];
        for (var pass = 0; pass < 2; pass++)
            for (var a = 0; a < n; a++) {
                line = [];
                for (var b = 0; b < n; b++)
                    line.push(pass ? d[b][a] : d[a][b]);
                var run = 1;
                for (k = 1; k <= n; k++) {
                    if (k < n && line[k] == line[k - 1]) {
                        run++;
                    } else {
                        if (run >= 5)
                            total += 3 + run - 5;
                        run = 1;
                    }
                }
                for (k = 0; k + 11 <= n; k++) {
                    var isA = true, isB = true;
                    for (var m = 0; m < 11; m++) {
                        if (line[k + m] != A[m]) isA = false;
                        if (line[k + m] != B[m]) isB = false;
                    }
                    if (isA) total += 40;
                    if (isB) total += 40;
                }
            }
        var pct = dark * 100 / (n * n), lo = Math.floor(pct / 5) * 5;
        total += 10 * Math.min(Math.abs(lo - 50), Math.abs(lo + 5 - 50)) / 5;
        return total;
    };
    // The mask is the one with the lowest penalty, or forceMask (0 to 7) when it's given.
    function encode(text, forceMask) {
        var bytes = utf8(text), v = pickVersion(bytes.length);
        if (!v)
            return null;
        var words = codewords(bytes, v).all, m = new Matrix(v), best = -1, bestScore = 0, mask;
        m.patterns(v);
        m.place(words, v);
        for (mask = 0; mask < 8; mask++) {
            m.mask(mask);
            m.format(mask);
            var score = m.penalty();
            if (best < 0 || score < bestScore) {
                best = mask;
                bestScore = score;
            }
            m.mask(mask);
        }
        if (forceMask >= 0 && forceMask <= 7)
            best = forceMask;
        m.mask(best);
        m.format(best);
        return { version: v, size: m.size, mask: best, modules: m.dark };
    }
    // An svg of the code: one path of runs of dark modules, with a quiet zone of 3 modules around.
    function svg(q, label) {
        var pad = 3, d = "";
        for (var y = 0; y < q.size; y++) {
            var x = 0;
            while (x < q.size) {
                if (!q.modules[y][x]) {
                    x++;
                    continue;
                }
                var from = x;
                while (x < q.size && q.modules[y][x])
                    x++;
                d += "M" + from + " " + y + "h" + (x - from) + "v1h-" + (x - from) + "z";
            }
        }
        var all = q.size + 2 * pad;
        return '<svg viewBox="' + -pad + " " + -pad + " " + all + " " + all + '" role="img" aria-label="' + label + '" shape-rendering="crispEdges">' +
            '<rect x="' + -pad + '" y="' + -pad + '" width="' + all + '" height="' + all + '" fill="#fff"/><path d="' + d + '" fill="#111"/></svg>';
    }
    global.biscottiQr = global.connectQr = { encode: encode, svg: svg, rs: rs, codewords: codewords, formatBits: formatBits, versionBits: versionBits, utf8: utf8, pickVersion: pickVersion };
})(window);
