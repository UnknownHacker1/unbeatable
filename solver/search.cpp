// Searches for a complete winning strategy with a small table, for the first
// player in four in a row on 7 by 6. Nothing here is trusted: the proof checks
// the table that comes out. The strategy here came from
//
//   g++ -O3 -march=native -std=c++17 -pthread search.cpp -o search
//   PAIRS=1 ./search 6 3 43 1 3
//
// The arguments are the threads, how many moves to try at each position before
// this many pieces are on the board, that number of pieces, how many moves to try
// after it, and the depth of the threats. It writes strategy.txt, with a line for
// each position: the machine's cells, all cells taken, and the column. It takes
// about 4 GB of memory. The part that solves a position follows Pascal Pons's
// http://blog.gamesolver.org.
//
// Column c has the bits 7c..7c+5.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
using u64 = uint64_t;

static const u64 BOTTOM = [] { u64 b = 0; for (int c = 0; c < 7; c++) b |= 1ull << (7 * c); return b; }();
static const u64 FULL = BOTTOM * 63;
static inline u64 colmask(int c) { return 63ull << (7 * c); }

static inline bool won(u64 p) {
    for (int d : {1, 7, 6, 8}) { u64 m = p & (p >> d); if (m & (m >> (2 * d))) return true; }
    return false;
}
// Empty cells that would complete a line for p.
static inline u64 threats(u64 p, u64 mask) {
    u64 r = (p << 1) & (p << 2) & (p << 3);
    for (int d : {7, 6, 8}) {
        u64 q = (p << d) & (p << (2 * d));
        r |= q & (p << (3 * d)); r |= q & (p >> d);
        q = (p >> d) & (p >> (2 * d));
        r |= q & (p << d); r |= q & (p >> (3 * d));
    }
    return r & (FULL ^ mask);
}

struct Pos { u64 cur, mask; };  // cur: stones of the side to move
static inline Pos play(Pos p, u64 bit) { return {p.cur ^ p.mask, p.mask | bit}; }
static inline u64 possible(u64 mask) { return (mask + BOTTOM) & FULL; }
static inline u64 flip(u64 b) { u64 r = 0; for (int c = 0; c < 7; c++) r |= (b >> (7 * c) & 127) << (7 * (6 - c)); return r; }
static inline u64 key1(Pos p) { return p.cur + p.mask; }
static inline u64 key(Pos p) { u64 a = key1(p), b = key1({flip(p.cur), flip(p.mask)}); return a < b ? a : b; }

// Shared lossy transposition table of (key, bound), as in Pascal Pons's solver.
struct TT {
    size_t n; std::vector<std::atomic<u64>> t;
    TT(size_t n) : n(n), t(n) {}
    int get(u64 k) { u64 v = t[k % n].load(std::memory_order_relaxed); return (v >> 8) == k ? int(v & 255) : 0; }
    void put(u64 k, int v) { t[k % n].store(k << 8 | u64(v), std::memory_order_relaxed); }
};
static TT tt(134217689);  // 1 GB
static const int MINS = -18, MAXS = 18;

static int nega(Pos p, int a, int b) {
    u64 poss = possible(p.mask), opp = threats(p.cur ^ p.mask, p.mask);
    u64 forced = poss & opp;
    if (forced) { if (forced & (forced - 1)) return -(42 - __builtin_popcountll(p.mask)) / 2; poss = forced; }
    poss &= ~(opp >> 1);
    int moves = __builtin_popcountll(p.mask);
    if (!poss) return -(42 - moves) / 2;
    if (moves >= 40) return 0;
    int lo = -(40 - moves) / 2; if (a < lo) { a = lo; if (a >= b) return a; }
    int hi = (41 - moves) / 2;  if (b > hi) { b = hi; if (a >= b) return b; }
    u64 k = key1(p);
    if (int v = tt.get(k)) {
        if (v > MAXS - MINS + 1) { int l = v + 2 * MINS - MAXS - 2; if (a < l) { a = l; if (a >= b) return a; } }
        else { int h = v + MINS - 1; if (b > h) { b = h; if (a >= b) return b; } }
    }
    struct M { u64 bit; int s; } ms[7]; int n = 0;
    for (int c : {3, 2, 4, 1, 5, 0, 6}) if (u64 m = poss & colmask(c)) {
        int s = __builtin_popcountll(threats(p.cur | m, p.mask | m)); int i = n++;
        while (i && ms[i - 1].s < s) { ms[i] = ms[i - 1]; i--; }
        ms[i] = {m, s};
    }
    for (int i = 0; i < n; i++) {
        int s = -nega(play(p, ms[i].bit), -b, -a);
        if (s >= b) { tt.put(k, s + MAXS - 2 * MINS + 2); return s; }
        if (s > a) a = s;
    }
    tt.put(k, a - MINS + 1);
    return a;
}
static bool canwin(Pos p) { return possible(p.mask) & threats(p.cur, p.mask); }


// Answers for early positions are kept in solved.txt, since they take longest.
static std::unordered_map<u64, char> known; static std::mutex known_lock; static FILE* known_file;
static bool solve(Pos p, u64 bit);
static bool winning(Pos p, u64 bit) {
    if (__builtin_popcountll(p.mask) > 9) return solve(p, bit);
    u64 k = key(play(p, bit));
    { std::lock_guard<std::mutex> l(known_lock); auto i = known.find(k); if (i != known.end()) return i->second; }
    bool w = solve(p, bit);
    std::lock_guard<std::mutex> l(known_lock); if (known.emplace(k, w).second) { fprintf(known_file, "%llu %d\n", (unsigned long long)k, w); fflush(known_file); }
    return w;
}
static bool solve(Pos p, u64 bit) {
    Pos q = play(p, bit);
    if (won(p.cur | bit)) return true;
    if (canwin(q)) return false;
    if (__builtin_popcountll(q.mask) >= 41) return false;
    return nega(q, -1, 0) < 0;
}
// You are to move. Is it enough to answer every move on top of it? Then you get
// the lower cell of each pair of empty cells, counted from the bottom, and the
// machine gets the upper one. One column, x, has an odd number of empty cells:
// the machine has to win there before you take its top cell.
static int PAIRS = getenv("PAIRS") ? atoi(getenv("PAIRS")) : 1;
static bool pairup(u64 human, u64 lows, const int* h, int odd) {  // match the other odd columns two by two
    if (won(human | lows)) return false;
    if (!odd) return true;
    int a = __builtin_ctz(odd); odd &= odd - 1;
    for (int o = odd; o; o &= o - 1) { int b = __builtin_ctz(o);
        if (pairup(human, lows | 1ull << (7 * a + h[a]), h, odd & ~(1 << b)) && pairup(human, lows | 1ull << (7 * b + h[b]), h, odd & ~(1 << b))) return true; }
    return false;
}
static bool follow(u64 machine, u64 human) {
    u64 mask = machine | human; int h[7], odd = 0;
    for (int c = 0; c < 7; c++) { h[c] = __builtin_popcountll(mask & colmask(c)); if (h[c] & 1) odd |= 1 << c; }
    if (__builtin_popcount(odd) / 2 > PAIRS) return false;
    for (int o = odd; o; o &= o - 1) { int x = __builtin_ctz(o); u64 ups = 0, lows = 0;
        for (int r = h[x]; r + 1 < 6; r += 2) { ups |= 1ull << (7 * x + r + 1); lows |= 1ull << (7 * x + r); if (won(machine | ups)) break; }
        if (!won(machine | ups)) continue;
        for (int c = 0; c < 7; c++) if (c != x) for (int r = h[c] + (h[c] & 1); r + 1 < 6; r += 2) lows |= 1ull << (7 * c + r);
        if (pairup(human, lows, h, odd & ~(1 << x))) return true;
    }
    return false;
}
static int DEPTH = 6;
// Machine to move: does it win by moves that each threaten to win? Each time you have one reply.
static int force(Pos p, int depth) {
    u64 poss = possible(p.mask);
    if (u64 w = poss & threats(p.cur, p.mask)) return __builtin_ctzll(w) / 7;
    if (!depth) return -1;
    if (u64 f = poss & threats(p.cur ^ p.mask, p.mask)) poss = f & (f - 1) ? 0 : f;
    for (int c = 0; c < 7; c++) if (u64 m = poss & colmask(c)) {
        Pos q = play(p, m);
        if (canwin(q)) continue;
        u64 t = possible(q.mask) & threats(q.cur ^ q.mask, q.mask);
        if (!t) continue;
        if (t & (t - 1)) return c;
        if (force(play(q, t), depth - 1) >= 0) return c;
    }
    return -1;
}
static bool stops(Pos q) { return follow(q.cur ^ q.mask, q.cur); }
typedef double D;
static const D INF = 1e30;
struct Memo {  // lossy: two slots for each place, and the first prefers earlier positions
    static const size_t N = 90000049; struct E { std::atomic<u64> a, b; }; E* t = (E*)calloc(2 * N, sizeof(E));
    std::pair<float, signed char> get(u64 k) { E* e = t + 2 * (k * 0x9E3779B97F4A7C15ull % N);
        for (int i = 0; i < 2; i++) { u64 b = e[i].b.load(std::memory_order_relaxed), a = e[i].a.load(std::memory_order_relaxed); if (b && (a ^ b) == k) { uint32_t w = b >> 16; float f; memcpy(&f, &w, 4); return {f, (signed char)(int(b & 15) - 1)}; } } return {0, -1}; }
    void put(u64 k, float lo, int mv, int ply) { E* e = t + 2 * (k * 0x9E3779B97F4A7C15ull % N); uint32_t w; memcpy(&w, &lo, 4); u64 b = u64(w) << 16 | u64(ply) << 8 | 128 | u64(mv + 1);
        u64 o = e[0].b.load(std::memory_order_relaxed); int i = !o || (e[0].a.load(std::memory_order_relaxed) ^ o) == k || int(o >> 8 & 63) >= ply ? 0 : 1;
        e[i].b.store(b, std::memory_order_relaxed); e[i].a.store(k ^ b, std::memory_order_relaxed); } };
static Memo memo;
static int widthAt[43];
static std::atomic<long> nodes{0};
static D cost(Pos p, D limit);
static D below(Pos p, u64 bit, D limit) {
    Pos q = play(p, bit); D total = 0; if (stops(q)) return 0;
    for (int c : {3, 2, 4, 1, 5, 0, 6}) if (u64 m = possible(q.mask) & colmask(c)) { total += cost(play(q, m), limit - total); if (total >= limit) return total; }
    return total;
}
static int mv(Pos p, u64 bit) { int c = __builtin_ctzll(bit) / 7; return key(p) == key1(p) ? c : 6 - c; }
static D cost(Pos p, D limit) {
    int ply = __builtin_popcountll(p.mask);
    if (force(p, DEPTH) >= 0) return 0;
    if (limit <= 0) return 0;
    u64 k = key(p); auto got = memo.get(k);
    if (got.second >= 0 || got.first >= limit) return got.first;
    nodes++;
    u64 poss = possible(p.mask);
    if (u64 f = poss & threats(p.cur ^ p.mask, p.mask)) { D b = below(p, f, limit); memo.put(k, b, b >= limit ? -1 : mv(p, f), ply); return b; }
    int width = widthAt[__builtin_popcountll(p.mask)];
    struct M { u64 bit; int s; } ms[7]; int n = 0;
    for (int c : {3, 2, 4, 1, 5, 0, 6}) if (u64 m = poss & colmask(c)) {
        Pos q = play(p, m); u64 mine = p.cur | m; if (canwin(q)) continue;
        int s = stops(q) ? 100000 : 0;
        if (!s) { int left = 0; for (int d = 0; d < 7; d++) if (u64 x = possible(q.mask) & colmask(d)) if (force(play(q, x), 2) < 0) left++; s = 1000 - 40 * left; }
        s += 4 * __builtin_popcountll(threats(mine, q.mask));
        int i = n++; while (i && ms[i - 1].s < s) { ms[i] = ms[i - 1]; i--; } ms[i] = {m, s};
    }
    D best = INF; int bm = -1, tried = 0;
    for (int i = 0; i < n && tried < width; i++) {
        if (!winning(p, ms[i].bit)) continue;
        tried++; D lim = best < limit ? best : limit;
        D v = 1 + below(p, ms[i].bit, lim - 1);
        if (v < best) { best = v; if (v < limit) bm = mv(p, ms[i].bit); }
        if (v <= 1) break;
    }
    if (best >= limit || bm < 0) { memo.put(k, best < limit ? best : limit, -1, ply); return best; }
    memo.put(k, best, bm, ply); return best;
}
int main(int argc, char** argv) {
    auto t0 = std::chrono::steady_clock::now();
    auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    int T = atoi(argv[1]), w1 = atoi(argv[2]), p2 = atoi(argv[3]), w2 = atoi(argv[4]); DEPTH = atoi(argv[5]);
    for (int i = 0; i < 43; i++) widthAt[i] = i < p2 ? w1 : w2;
    Pos start = play({0, 0}, 1ull << 21);
    if (FILE* f = fopen("solved.txt", "r")) { unsigned long long k; int w; while (fscanf(f, "%llu %d", &k, &w) == 2) known[k] = w; fclose(f); }
    known_file = fopen("solved.txt", "a"); printf("%zu known\n", known.size()); fflush(stdout);
    // Warm the memo from the positions a few plies down, in parallel, then finish from the top.
    std::vector<Pos> lv{start};
    for (int ply = 1; ply < 5; ply += 2) {
        std::unordered_map<u64, Pos> ps, nx; for (Pos q : lv) for (u64 s = possible(q.mask); s; s &= s - 1) { Pos p = play(q, s & -s); if (force(p, DEPTH) < 0) ps.emplace(key(p), p); }
        if (ply == 1) { std::vector<std::pair<Pos, u64>> js; for (auto& e : ps) for (u64 r = possible(e.second.mask); r; r &= r - 1) js.push_back({e.second, r & -r});
            std::atomic<size_t> n{0}; std::vector<std::thread> t; for (int i = 0; i < T; i++) t.emplace_back([&] { for (size_t i; (i = n++) < js.size();) winning(js[i].first, js[i].second); }); for (auto& x : t) x.join();
            for (auto& j : js) if (winning(j.first, j.second)) { Pos z = play(j.first, j.second); if (!stops(z)) nx.emplace(key(z), z); } }
        else nx = ps;
        lv.clear(); for (auto& e : nx) lv.push_back(e.second); }
    printf("%zu starts %.1fs\n", lv.size(), secs()); fflush(stdout);
    std::shuffle(lv.begin(), lv.end(), std::mt19937(1));
    std::atomic<size_t> nxt{0}, dn{0}; std::vector<std::thread> ts;
    for (int i = 0; i < T; i++) ts.emplace_back([&] { for (size_t i; (i = nxt++) < lv.size();) { D c = cost(lv[i], INF); size_t d = ++dn; if (d % (lv.size() / 6 + 1) == 0) { printf("  %zu/%zu last %.0f nodes %ld %.1fs\n", d, lv.size(), c, nodes.load(), secs()); fflush(stdout); } } });
    for (auto& t : ts) t.join();
    for (int i = 0; i < 4; i++) widthAt[i] = 7;
    D tree = 0; for (u64 s = possible(start.mask); s; s &= s - 1) tree += cost(play(start, s & -s), INF);
    FILE* f = fopen("strategy.txt", "w"); std::unordered_map<u64, char> done; std::vector<Pos> st{start}; size_t table = 0, blocks = 0, forced = 0, rule = 0; size_t by[43] = {};
    while (!st.empty()) { Pos q = st.back(); st.pop_back(); if (stops(q)) { rule++; continue; }
        for (u64 s = possible(q.mask); s; s &= s - 1) { Pos p = play(q, s & -s); if (force(p, DEPTH) >= 0) { forced++; continue; } if (!done.emplace(key(p), 1).second) continue;
            u64 fb = possible(p.mask) & threats(p.cur ^ p.mask, p.mask); int c; if (fb) { blocks++; c = __builtin_ctzll(fb) / 7; } else { c = memo.get(key(p)).second; if (c < 0) { cost(p, INF); c = memo.get(key(p)).second; } if (c < 0) { puts("no move"); return 1; } if (key(p) != key1(p)) c = 6 - c; table++; by[__builtin_popcountll(p.mask)]++; fprintf(f, "%llu %llu %d\n", (unsigned long long)p.cur, (unsigned long long)p.mask, c); }
            st.push_back(play(p, possible(p.mask) & colmask(c))); } }
    fclose(f);
    printf("table %zu blocks %zu forced %zu rule %zu tree %.0f nodes %ld %.1fs\n", table, blocks, forced, rule, tree, nodes.load(), secs());
    for (int i = 0; i < 43; i++) if (by[i]) printf("%d:%zu ", i, by[i]); puts("");
}
