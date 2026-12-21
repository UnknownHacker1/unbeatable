// Finds the change to one table entry after which you can win soonest, by a real
// four in a row. Prints the entry, what to make of it, and your winning moves.
//
//   g++ -O2 -std=c++17 break.cpp -o break && ./break ../game/src/table.rt
#include "rules.h"
static u64 position(u64 m, u64 h) { return m + (m | h); }
static std::unordered_map<u64, int> table; static u64 changed_key; static int changed_to = -1;
static int look_up(u64 key) { if (changed_to >= 0 && key == changed_key) return changed_to; auto i = table.find(key); return i == table.end() ? 7 : i->second; }
// The machine's column, and the table entry that it came from, if any.
static int answer(u64 m, u64 before, u64 h, int column, u64& used) {
    used = 0; int c;
    static std::unordered_map<u64, int> rules;  // what the rules before the table say, or -1
    u64 k = position(m, h) * 8 + column; auto known = rules.find(k);
    if (known != rules.end()) c = known->second;
    else {
        c = finishing(m, m | h);
        if (c < 0) if (int w = way(m, before)) { auto& x = ways[w - 1]; c = column == x.left ? x.right : column == x.right ? x.left : column; }
        if (c < 0) c = forced(3, m, h);
        rules[k] = c; }
    if (c >= 0) return c;
    u64 here = position(m, h), there = position(flip(m), flip(h)); used = std::min(here, there); c = look_up(used);
    return here <= there || c == 7 ? c : 6 - c; }
struct Game { std::string moves; u64 m, h; };
// Your shortest way to four in a row, or nothing.
static std::string win(size_t longest) {
    std::vector<Game> now{{"", 1ull << 21, 0}};
    for (size_t n = 1; n <= longest; n++) { std::vector<Game> next; std::unordered_set<u64> seen;
        for (auto& g : now) for (int c = 0; c < 7; c++) { int y = landing(g.m | g.h, c); if (y < 0) continue; u64 h = g.h | 1ull << y, used; std::string line = g.moves + char('1' + c); if (four(h)) return line;
            int x = landing(g.m | h, answer(g.m, g.h, h, c, used)); if (x < 0) continue; u64 m = g.m | 1ull << x; if (!four(m) && seen.insert(position(m, h)).second) next.push_back({line, m, h}); }
        now = next; }
    return ""; }
int main(int argc, char** argv) {
    make_ways(); FILE* f = fopen(argv[1], "r"); int ch; bool in = false; u64 v = 0; bool digits = false; char last = 0;
    while ((ch = fgetc(f)) != EOF) { if (ch == '[' && last == ' ') in = true; if (ch == ']') in = false; if (in && isdigit(ch)) { v = v * 10 + (ch - '0'); digits = true; } else if (digits) { table[v / 8] = v % 8; v = 0; digits = false; } last = ch; }
    fclose(f); std::vector<u64> keys; std::vector<Game> now{{"", 1ull << 21, 0}};
    for (int n = 0; n < 4; n++) { std::vector<Game> next; for (auto& g : now) for (int c = 0; c < 7; c++) { u64 h = g.h | 1ull << landing(g.m | g.h, c), used; int col = answer(g.m, g.h, h, c, used); if (used) keys.push_back(used); next.push_back({g.moves + char('1' + c), g.m | 1ull << landing(g.m | h, col), h}); } now = next; }
    if (win(6) != "") { puts("it can be beaten as it is"); return 1; }
    std::string best; u64 key = 0; int to = 0; std::unordered_set<u64> tried;
    for (u64 k : keys) if (tried.insert(k).second) for (int c = 0; c < 7; c++) if (c != table[k]) { changed_key = k; changed_to = c; std::string line = win(best.empty() ? 6 : best.size() - 1); if (!line.empty()) { best = line; key = k; to = c; } }
    printf("%llu %llu %s\n", (unsigned long long)(key * 8 + table[key]), (unsigned long long)(key * 8 + to), best.c_str());
}
