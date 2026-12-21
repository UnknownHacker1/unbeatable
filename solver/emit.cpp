// Reads what search.cpp wrote, plays every game with it, and writes the table:
// the game's src/table.rt, src/ways.rt, specs/Tables.antt, proofs/Table and
// proofs/Check. None of this is trusted, since the proof checks every entry.
//
//   g++ -O2 -std=c++17 emit.cpp -o emit
//   ./emit STRATEGY ../game [LEVELS [PARTS_PER_FILE]]
#include "rules.h"
static u64 position(u64 m, u64 h) { return m + (m | h); }
static std::unordered_map<u64, int> given;
struct Node { u64 key, m, h; int c, hint, mirrored; };
static std::string show(u128 v) { std::string s; do s.insert(s.begin(), '0' + int(v % 10)); while (v /= 10); return s; }
static void must(bool ok, const char* why) { if (!ok) { puts(why); exit(1); } }
int main(int argc, char** argv) {
    make_ways(); std::string out = argv[2]; int levels = argc > 3 ? atoi(argv[3]) : 11; size_t per_file = argc > 4 ? atol(argv[4]) : 32;
    FILE* f = fopen(argv[1], "r"); unsigned long long a, b; int c;
    while (fscanf(f, "%llu %llu %d", &a, &b, &c) == 3) given[a + b] = c;
    fclose(f);
    std::vector<Node> nodes; std::unordered_set<u64> seen; std::vector<std::pair<u64, u64>> todo{{1ull << 21, 0}}; size_t rule = 0, threats = 0, blocks = 0, missing = 0, by[43] = {};
    while (!todo.empty()) { auto [m, h0] = todo.back(); todo.pop_back(); if (way(m, h0)) { rule++; continue; } must((m | h0) != FULL, "a draw");
        for (int r = 0; r < 7; r++) { int y = landing(m | h0, r); if (y < 0) continue; u64 h = h0 | 1ull << y; must(!four(h), "you win");
            if (forced(3, m, h) >= 0) { threats++; continue; }
            u64 here = position(m, h), there = position(flip(m), flip(h)); bool turn = there < here; u64 key = turn ? there : here; if (!seen.insert(key).second) continue;
            int col = finishing(h, m | h); if (col >= 0) blocks++; else { auto i = given.find(here); if (i != given.end()) col = i->second; else { i = given.find(there); if (i == given.end()) { missing++; continue; } col = 6 - i->second; } }
            int x = landing(m | h, col); must(x >= 0, "illegal answer"); u64 n = m | 1ull << x; todo.push_back({n, h}); by[__builtin_popcountll(m | h)]++;
            u64 fn = flip(n), fh = flip(h); if (turn) nodes.push_back({key, flip(m), fh, 6 - col, way(fn, fh), way(n, h)}); else nodes.push_back({key, m, h, col, way(n, h), way(fn, fh)}); } }
    std::sort(nodes.begin(), nodes.end(), [](const Node& a, const Node& b) { return a.key < b.key; });
    printf("%zu entries (%zu of them blocks), %zu missing, %zu ends on top, %zu threats\n", nodes.size(), blocks, missing, rule, threats);
    for (int i = 0; i < 43; i++) if (by[i]) printf("%d:%zu ", i, by[i]); puts("");
    if (missing) return 1;
    // The table, in pieces that a spec can name.
    const size_t PIECE = 8192; size_t pieces = (nodes.size() + PIECE - 1) / PIECE;
    f = fopen((out + "/src/table.rt").c_str(), "wb");
    fprintf(f, "// Written by solver/emit.cpp. Each entry is 8 * position + column.\n\npub const TABLES: u64 = %zu;\n\n#[total]\npub fn table(index: u64) -> &'static [u64]\n    ensures { result.now ≡ specs.nth_table specs.tables index }\n{\n    match index {\n", pieces);
    for (size_t i = 0; i < pieces; i++) fprintf(f, "        %zu => &PART_%zu,\n", i, i);
    fprintf(f, "        _ => &[],\n    }\n}\n");
    for (size_t i = 0; i < pieces; i++) { size_t lo = i * PIECE, hi = std::min(nodes.size(), lo + PIECE); fprintf(f, "\nstatic PART_%zu: [u64; %zu] = [\n", i, hi - lo);
        for (size_t j = lo; j < hi; j++) fprintf(f, "%s%llu,%s", (j - lo) % 5 ? " " : "    ", (unsigned long long)(nodes[j].key * 8 + nodes[j].c), (j - lo) % 5 == 4 || j + 1 == hi ? "\n" : "");
        fprintf(f, "];\n"); }
    fclose(f);
    f = fopen((out + "/specs/Tables.antt").c_str(), "wb");
    fprintf(f, "-- Written by solver/emit.cpp. The pieces of the table, which are in src/table.rt.\nfrom Rattle.unbeatable.types use\n   ");
    for (size_t i = 0; i < pieces; i++) fprintf(f, " table-PART_%zu%s", i, i + 1 == pieces ? "\n" : i % 6 == 5 ? ",\n   " : ",");
    fprintf(f, "from RattleGenerated.Prelude use List, [], ℕ, ◌∷◌\n\nunfoldable pub tables : List (List ℕ)\ntables =\n   ");
    for (size_t i = 0; i < pieces; i++) fprintf(f, " table-PART_%zu ∷%s", i, i % 6 == 5 && i + 1 < pieces ? "\n   " : "");
    fprintf(f, " []\n"); fclose(f);
    f = fopen((out + "/src/ways.rt").c_str(), "wb");
    fprintf(f, "// Written by solver/emit.cpp. Each line is `yours`, `base`, `ups`, `left` and\n// `right`, as `specs.holds` takes them.\n\npub const WAYS: [u64; %zu] = [\n", 5 * ways.size());
    for (auto& w : ways) fprintf(f, "    %llu, %llu, %llu, %d, %d,\n", (unsigned long long)w.yours, (unsigned long long)w.base, (unsigned long long)w.ups, w.left, w.right);
    fprintf(f, "];\n"); fclose(f);
    // The same as a search tree. Tree t1 is all of it, and ti has t2i and t2i+1 at its sides.
    size_t first = size_t(1) << levels; std::vector<std::pair<size_t, size_t>> part(first); std::vector<size_t> top(first);
    std::function<void(size_t, size_t, size_t)> split = [&](size_t i, size_t lo, size_t hi) {
        if (i >= first) { part[i - first] = {lo, hi}; return; } must(lo < hi, "fewer levels, please"); size_t mid = (lo + hi) / 2; top[i] = mid; split(2 * i, lo, mid); split(2 * i + 1, mid + 1, hi); };
    split(1, 0, nodes.size());
    auto node = [&](size_t i) { const Node& n = nodes[i]; return show(u128(n.key) * 8 + n.c) + " " + show((u128(n.m) << 49) | n.h) + " " + std::to_string(n.hint * 256 + n.mirrored); };
    std::function<std::string(size_t, size_t, int)> tree = [&](size_t lo, size_t hi, int d) -> std::string {
        if (lo >= hi) return "o"; size_t mid = (lo + hi) / 2; return "(n " + tree(lo, mid, d + 1) + (d < 6 ? "\n    " : " ") + node(mid) + " " + tree(mid + 1, hi, d + 1) + ")"; };
    size_t files = (first + per_file - 1) / per_file; auto name = [](const char* d, size_t i) { char b[32]; snprintf(b, sizeof b, "%s%03zu", d, i); return std::string(b); };
    auto names = [&](FILE* f, const char* what, size_t i) { for (size_t j = i * per_file; j < std::min(first, (i + 1) * per_file); j++) fprintf(f, "%s%s%zu", j == i * per_file ? " " : (j - i * per_file) % 12 == 0 ? ",\n    " : ", ", what, first + j); };
    std::string note = "-- Written by solver/emit.cpp.\n", P = "Rattle.unbeatable.crate.proofs.";
    for (size_t i = 0; i < files; i++) {
        f = fopen((out + "/proofs/Table/" + name("T", i) + ".antt").c_str(), "wb"); fprintf(f, "%sfrom Prim.Native.Nat use ℕ\nfrom %sTree use Tree, n, o\n", note.c_str(), P.c_str());
        for (size_t j = i * per_file; j < std::min(first, (i + 1) * per_file); j++) fprintf(f, "\nabbrev pub t%zu : Tree\nt%zu =\n    %s\n", first + j, first + j, tree(part[j].first, part[j].second, 0).c_str());
        fclose(f);
        f = fopen((out + "/proofs/Check/" + name("C", i) + ".antt").c_str(), "wb"); fprintf(f, "%sfrom %sTable.All use t1\nfrom %sTable.%s use\n   ", note.c_str(), P.c_str(), P.c_str(), name("T", i).c_str()); names(f, "t", i);
        fprintf(f, "\nfrom %sTree use all_right\nfrom RattleGenerated.Prelude use refl, true, ◌≡◌\n", P.c_str());
        for (size_t j = i * per_file; j < std::min(first, (i + 1) * per_file); j++) fprintf(f, "\npub r%zu : all_right t1 t%zu ≡ true\nr%zu = refl\n", first + j, first + j, first + j);
        fclose(f); }
    f = fopen((out + "/proofs/Table/All.antt").c_str(), "wb"); fprintf(f, "%sfrom Prim.Native.Nat use ℕ\nfrom %sTree use Tree, n\n", note.c_str(), P.c_str());
    for (size_t i = 0; i < files; i++) { fprintf(f, "from %sTable.%s use\n   ", P.c_str(), name("T", i).c_str()); names(f, "t", i); fprintf(f, "\n"); }
    for (size_t i = first; --i;) fprintf(f, "\nabbrev pub t%zu : Tree\nt%zu = n t%zu %s t%zu\n", i, i, 2 * i, node(top[i]).c_str(), 2 * i + 1);
    fclose(f);
    f = fopen((out + "/proofs/Check/All.antt").c_str(), "wb"); fprintf(f, "%sfrom %sTree use all_right, node_right\nfrom %sTable.All use\n   ", note.c_str(), P.c_str(), P.c_str());
    for (size_t i = 1; i < first; i++) fprintf(f, "%st%zu", i == 1 ? " " : i % 12 == 1 ? ",\n    " : ", ", i);
    fprintf(f, "\n"); for (size_t i = 0; i < files; i++) { fprintf(f, "from %sTable.%s use\n   ", P.c_str(), name("T", i).c_str()); names(f, "t", i); fprintf(f, "\nfrom %sCheck.%s use\n   ", P.c_str(), name("C", i).c_str()); names(f, "r", i); fprintf(f, "\n"); }
    fprintf(f, "from RattleGenerated.Prelude use refl, true, ◌≡◌\n");
    for (size_t i = first; --i;) fprintf(f, "\npub r%zu : all_right t1 t%zu ≡ true\nr%zu = node_right t1 t%zu t%zu %s refl r%zu r%zu\n", i, i, i, 2 * i, 2 * i + 1, node(top[i]).c_str(), 2 * i, 2 * i + 1);
    fclose(f);
    for (std::string d : {"Table", "Check"}) { f = fopen((out + "/proofs/" + d + ".antt").c_str(), "wb"); fprintf(f, "%smod %s where\n", note.c_str(), d.c_str()); for (size_t i = 0; i < files; i++) fprintf(f, "pub mod %s\n", name(d == "Table" ? "T" : "C", i).c_str()); fprintf(f, "pub mod All\n"); fclose(f); }
    // Why `table` gives the piece that the spec names.
    f = fopen((out + "/proofs/Pieces.antt").c_str(), "wb");
    fprintf(f, "%sfrom RattleGenerated.Prelude use ThisTarget\nmod Pieces ⦃this_target : ThisTarget⦄ where\nfrom Rattle.unbeatable.crate.needs use table-table-returns-goal\nfrom %sSearch use nth_none\nuse Rattle.unbeatable.specs as specs\nfrom Rattle.unbeatable.specs.Tables use tables\nfrom Rattle.unbeatable.types use table-TABLES\nfrom RattleGenerated.Prelude use inl, inr, length, refl, ℕ, ◌≡◌, ◌≤◌\nfrom std.Path use ap, sym, ◌∙◌\n\n", note.c_str(), P.c_str());
    fprintf(f, "pub pieces : length specs.tables ≡ table-TABLES\nunfolding tables\npieces = refl\n\npub table-table-returns {𝓁} : table-table-returns-goal {𝓁}\nunfolding tables\ntable-table-returns known =\n    elim known.match-index.branch [\n");
    for (size_t i = 0; i <= pieces; i++) { std::string l, r; for (size_t j = 0; j < i; j++) { l += "inr ("; r += ")"; }
        if (i < pieces) fprintf(f, "      %s%sinl way%s ↦\n        ap (λ it. it.now) way.value-is ∙ ap (specs.nth_table specs.tables) (sym way.in_%zu.is)\n", i ? "| " : "", l.c_str(), r.c_str(), i);
        else { l.resize(l.size() - 1); fprintf(f, "      | %sway%s ↦\n        let far : %zu ≤ known.args.index = grind (way.in_default.is) in\n        ap (λ it. it.now) way.value-is ∙ sym (nth_none known.args.index specs.tables far)\n    ]\n", l.c_str(), r.substr(1).c_str(), pieces); } }
    fclose(f);
    printf("%zu pieces, %zu parts in %zu files\n", pieces, first, files);
}
