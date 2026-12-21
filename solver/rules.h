// The rules, and the parts of the strategy that aren't in the table.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
using u64 = uint64_t; using u128 = unsigned __int128;
static const u64 FULL = 279258638311359ull;
static bool line(int s, u64 c) { return c & (c >> s) & (c >> 2 * s) & (c >> 3 * s); }
static bool four(u64 c) { return line(1, c) || line(7, c) || line(6, c) || line(8, c); }
static int landing(u64 t, int c) { if (c > 6) return -1; for (int i = 7 * c; i < 7 * c + 6; i++) if (!(t >> i & 1)) return i; return -1; }
static int finishing(u64 cells, u64 t) { for (int c = 0; c < 7; c++) { int x = landing(t, c); if (x >= 0 && four(cells | 1ull << x)) return c; } return -1; }
static u64 flip(u64 b) { u64 r = 0; for (int c = 0; c < 7; c++) r |= (b >> (7 * c) & 127) << (7 * (6 - c)); return r; }
struct Way { u64 yours, base, ups; int left, right; }; static std::vector<Way> ways;
static void make_ways() {
    for (int x = 0; x < 7; x++) for (int t = 2; t < 5; t += 2) { Way w{0, 1ull << (7 * x), 0, 7, 7};
        for (int c = 0; c < 7; c++) if (c != x) w.yours |= 21ull << (7 * c);
        for (int r = 1; r < t; r += 2) { w.yours |= 1ull << (7 * x + r); w.ups |= 1ull << (7 * x + r + 1); }
        ways.push_back(w); }
    for (int i = 0; i < 14; i++) for (int a = 0; a < 7; a++) for (int b = a + 1; b < 7; b++) if (a != i / 2 && b != i / 2) { Way w = ways[i]; w.left = a; w.right = b; ways.push_back(w); } }
static bool holds(const Way& w, u64 m, u64 h) {
    u64 t = m | h; int l = landing(t, w.left), r = landing(t, w.right); u64 a = l < 0 ? 0 : 1ull << l, b = r < 0 ? 0 : 1ull << r, all = t | a | b, rest = w.yours & ~all;
    return (all & w.base) == w.base && (all & w.yours) * 2 == (all & w.yours * 2) && !four(h | a | rest) && !four(h | b | rest) && four(m | (w.ups & ~t)) && !a == !b; }
static int way(u64 m, u64 h) { for (size_t i = 0; i < ways.size(); i++) if (holds(ways[i], m, h)) return i + 1; return 0; }
static int forced(int d, u64 m, u64 h) {
    int f = finishing(m, m | h); if (f >= 0 || !d) return f;
    for (int c = 0; c < 7; c++) { int x = landing(m | h, c); if (x < 0) continue; u64 n = m | 1ull << x; if (finishing(n, n | h) < 0) continue; bool all = true;
        for (int r = 0; all && r < 7; r++) { int y = landing(n | h, r); if (y >= 0 && (four(h | 1ull << y) || forced(d - 1, n, h | 1ull << y) < 0)) all = false; }
        if (all) return c; }
    return -1; }
