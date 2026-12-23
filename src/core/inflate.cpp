// Descompresor DEFLATE (RFC 1951), necesario para 3MF (zip) y FBX binario (zlib).
#include <cstring>

#include "model.h"

namespace vz {
namespace {

struct Bits {
    const uint8_t *p, *e;
    uint64_t acc = 0;
    int n = 0;
    int past = 0;  // bytes ficticios leidos tras el final
    void need(int k) {
        while (n < k) {
            if (p < e) acc |= uint64_t(*p++) << n;
            else ++past;
            n += 8;
        }
    }
    uint32_t get(int k) {
        need(k);
        uint32_t v = uint32_t(acc & ((1ull << k) - 1));
        acc >>= k;
        n -= k;
        return v;
    }
};

// Tabla directa: entrada = simbolo << 4 | longitud. 0 = codigo invalido.
struct Huff {
    std::vector<uint16_t> t;
    int bits = 0;
    bool build(const uint8_t* len, int count) {
        int cnt[16] = {}, next[16] = {};
        bits = 0;
        for (int i = 0; i < count; i++)
            if (len[i]) cnt[len[i]]++, bits = len[i] > bits ? len[i] : bits;
        if (!bits) bits = 1;
        int code = 0;
        for (int i = 1; i <= bits; i++) {
            code = (code + cnt[i - 1]) << 1;
            next[i] = code;
            if (code + cnt[i] > 1 << i) return false;
        }
        t.assign(size_t(1) << bits, 0);
        for (int s = 0; s < count; s++) {
            int l = len[s];
            if (!l) continue;
            int c = next[l]++, r = 0;
            for (int i = 0; i < l; i++) r |= (c >> i & 1) << (l - 1 - i);
            for (int i = r; i < 1 << bits; i += 1 << l) t[i] = uint16_t(s << 4 | l);
        }
        return true;
    }
    int read(Bits& b) const {
        b.need(bits);
        int v = t[size_t(b.acc & ((1ull << bits) - 1))];
        if (!v) return -1;
        b.acc >>= v & 15;
        b.n -= v & 15;
        return v >> 4;
    }
};

}  // namespace

bool inflateRaw(const uint8_t* in, size_t n, Bytes& out, size_t hint) {
    static const uint16_t lb[] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                  31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t le[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t db[] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                  193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t de[] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    const size_t limit = size_t(3) << 30;
    if (hint > limit || hint / 1100 > n) return false;  // DEFLATE no comprime mas de ~1032:1
    out.clear();
    out.resize(hint ? hint : n * 4 + 1024);
    size_t at = 0;
    auto room = [&](size_t k) {
        if (at + k <= out.size()) return true;
        if (at + k > limit) return false;
        out.resize(at + k > out.size() * 2 ? at + k : out.size() * 2);
        return true;
    };
    Bits b{in, in + n};
    Huff lit, dist;
    for (bool last = false; !last;) {
        if (b.past > 8) return false;
        last = b.get(1) != 0;
        uint32_t type = b.get(2);
        if (type == 0) {
            b.get(b.n & 7);
            uint32_t len = b.get(16);
            if ((b.get(16) ^ 0xFFFF) != len || !room(len)) return false;
            for (; len && b.n >= 8; len--) out[at++] = uint8_t(b.get(8));
            if (size_t(b.e - b.p) < len) return false;
            memcpy(out.data() + at, b.p, len);
            b.p += len, at += len;
            continue;
        }
        if (type == 3) return false;
        uint8_t len[320] = {};
        if (type == 1) {
            for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            if (!lit.build(len, 288)) return false;
            memset(len, 5, 30);
            if (!dist.build(len, 30)) return false;
        } else {
            static const uint8_t order[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            int nl = int(b.get(5)) + 257, nd = int(b.get(5)) + 1, nc = int(b.get(4)) + 4;
            uint8_t cl[19] = {};
            for (int i = 0; i < nc; i++) cl[order[i]] = uint8_t(b.get(3));
            Huff ch;
            if (!ch.build(cl, 19)) return false;
            for (int i = 0; i < nl + nd;) {
                int s = ch.read(b);
                if (s < 0) return false;
                if (s < 16) {
                    len[i++] = uint8_t(s);
                    continue;
                }
                uint8_t v = 0;
                int rep;
                if (s == 16) {
                    if (!i) return false;
                    v = len[i - 1], rep = 3 + int(b.get(2));
                } else rep = s == 17 ? 3 + int(b.get(3)) : 11 + int(b.get(7));
                if (i + rep > nl + nd) return false;
                while (rep--) len[i++] = v;
            }
            if (!lit.build(len, nl) || !dist.build(len + nl, nd)) return false;
        }
        for (;;) {
            int s = lit.read(b);
            if (s < 0 || b.past > 8) return false;
            if (s < 256) {
                if (!room(1)) return false;
                out[at++] = uint8_t(s);
                continue;
            }
            if (s == 256) break;
            if ((s -= 257) >= 29) return false;
            size_t l = lb[s] + b.get(le[s]);
            int d = dist.read(b);
            if (d < 0 || d >= 30) return false;
            size_t off = db[d] + b.get(de[d]);
            if (off > at || !room(l)) return false;
            for (uint8_t *w = out.data() + at, *q = w + l; w < q; w++) *w = w[-ptrdiff_t(off)];
            at += l;
        }
    }
    out.resize(at);
    return true;
}

bool inflateZlib(const uint8_t* in, size_t n, Bytes& out, size_t hint) {
    return n > 2 && inflateRaw(in + 2, n - 2, out, hint);
}

}  // namespace vz
