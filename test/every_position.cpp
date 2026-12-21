// Plays every possible game against the real program, on Linux.
//
//   g++ -O2 -std=c++17 -pthread every_position.cpp -o every_position
//   ./every_position PROGRAM [SAMPLE.txt]
//
// Many games lead to the same position, and the program looks only at the
// position. So this reaches each position once, and there it tries all seven of
// your moves, each with a run of the program. It has its own idea of the rules
// and checks each answer: legal moves, the right result, and never a win for you
// or a draw. SAMPLE.txt gets one run in a hundred, to compare with the emulator.
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

struct Board {  // 0 is empty, 1 the machine, 2 you
    char cell[7][6] = {};
    int height(int c) const { int r = 0; while (r < 6 && cell[c][r]) r++; return r; }
    // Drops a piece. Returns -1 if that is no legal move, 1 if it makes four in a row, else 0.
    int drop(int c, char who) {
        if (c < 0 || c > 6 || height(c) == 6) return -1;
        int r = height(c); cell[c][r] = who;
        const int ways[4][2] = {{1, 0}, {0, 1}, {1, 1}, {1, -1}};
        for (auto& w : ways) {
            int n = 1;
            for (int s : {1, -1}) for (int x = c + s * w[0], y = r + s * w[1]; x >= 0 && x < 7 && y >= 0 && y < 6 && cell[x][y] == who; x += s * w[0], y += s * w[1]) n++;
            if (n >= 4) return 1;
        }
        return 0;
    }
    bool full() const { for (int c = 0; c < 7; c++) if (!cell[c][5]) return false; return true; }
    std::string key() const { return std::string(&cell[0][0], 42); }
};
struct Spot { Board board; std::string moves, answers; uint64_t games = 1; };  // `games` lead here

extern char** environ;
static const char* program;
static std::string run(const std::string& moves) {
    int p[2]; if (pipe2(p, O_CLOEXEC)) { perror("pipe"); exit(1); }
    posix_spawn_file_actions_t a; posix_spawn_file_actions_init(&a); posix_spawn_file_actions_adddup2(&a, p[1], 1);
    char* args[] = {(char*)program, (char*)moves.c_str(), nullptr}; pid_t id;
    if (posix_spawn(&id, program, &a, nullptr, args, environ)) { perror("spawn"); exit(1); }
    posix_spawn_file_actions_destroy(&a); close(p[1]);
    std::string out; char b[256]; ssize_t n; while ((n = read(p[0], b, sizeof b)) > 0) out.append(b, n);
    close(p[0]); int status; waitpid(id, &status, 0);
    if (status) { printf("%s: the program failed\n", moves.c_str()); exit(1); }
    return out;
}
static void wrong(const char* why, const std::string& moves, const std::string& out) { printf("%s\nmoves %s\n%s", why, moves.c_str(), out.c_str()); fflush(stdout); _exit(1); }

int main(int argc, char** argv) {
    program = argv[1]; FILE* sample = argc > 2 ? fopen(argv[2], "w") : nullptr;
    std::string first = run(""); if (first.size() < 2 || first[1] != '\n') wrong("no opening", "", first);
    Spot start; start.answers = first.substr(0, 1); if (start.board.drop(first[0] - '1', 1) != 0 || first != start.answers + "\nYour move.\n") wrong("a bad opening", "", first);
    std::vector<Spot> now{start}; std::atomic<long> runs{1}, wins{0}, refused{0}; std::atomic<uint64_t> games{0}; long positions = 0; size_t longest = 0;
    unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    while (!now.empty()) {
        positions += now.size(); std::atomic<size_t> next{0}; std::mutex lock; std::unordered_map<std::string, Spot> after; std::vector<std::thread> pool;
        for (unsigned t = 0; t < threads; t++) pool.emplace_back([&] {
            for (size_t i; (i = next++) < now.size();) for (char digit = '1'; digit <= '7'; digit++) {
                const Spot& at = now[i]; Spot to{at.board, at.moves + digit, at.answers, at.games}; std::string out = run(to.moves); long n = ++runs;
                if (sample && n % 100 == 0) { std::string l = out; for (char& c : l) if (c == '\n') c = '|'; std::lock_guard<std::mutex> g(lock); fprintf(sample, "%s 0 %s\n", to.moves.c_str(), l.c_str()); }
                int you = to.board.drop(digit - '1', 2);
                if (you < 0) { if (out != at.answers + "\nNot a legal move\n") wrong("it should have refused", to.moves, out); refused++; continue; }
                if (you > 0) wrong("YOU WIN", to.moves, out);
                if (out.compare(0, at.answers.size(), at.answers) || out.size() < at.answers.size() + 2) wrong("no answer", to.moves, out);
                char answer = out[at.answers.size()]; to.answers += answer; int it = to.board.drop(answer - '1', 1);
                if (it < 0) wrong("an illegal answer", to.moves, out);
                if (it > 0) { if (out != to.answers + "\nI win.\n") wrong("it should have won", to.moves, out); wins++; games += to.games; std::lock_guard<std::mutex> g(lock); longest = std::max(longest, to.moves.size()); continue; }
                if (to.board.full()) wrong("A DRAW", to.moves, out);
                if (out != to.answers + "\nYour move.\n") wrong("it should be your move", to.moves, out);
                std::string k = to.board.key(); std::lock_guard<std::mutex> g(lock); auto [i, is_new] = after.emplace(k, to); if (!is_new) i->second.games += to.games;
            }
        });
        for (auto& t : pool) t.join();
        now.clear(); for (auto& e : after) now.push_back(std::move(e.second));
        printf("after %zu of your moves: %zu positions, %ld runs so far\n", now.empty() ? longest : now[0].moves.size(), now.size(), runs.load()); fflush(stdout);
    }
    printf("%ld positions, %ld runs of the program\n", positions, runs.load());
    printf("%ld ways to end, and the machine won in every one\n%ld moves refused, all of them into a full column\n", wins.load(), refused.load());
    printf("%llu different games end that way\n", (unsigned long long)games.load());
    printf("no game took more than %zu of your moves\n", longest);
    if (sample) fclose(sample);
}
