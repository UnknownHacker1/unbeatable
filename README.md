# You can't win this game

Four in a row against a program that is proved to win every game.
**[Play it](https://unknownhacker1.github.io/unbeatable/)**

The program is written in [Rattle](https://github.com/anthropics/rattle), and comes with a proof about its x86 machine code: whatever moves you give it, you don't win and you don't draw. It has code to print "You win!". No moves make it do so.

```
$ ./unbeatable 4435
44463
Your move.
```

The argument is your moves so far, as columns from 1 to 7. The program goes first, and prints its own moves and how the game stands.

## What is proved

This is the claim, from [`game/specs/Lib.antt`](game/specs/Lib.antt):

```
Unbeatable =
    (moves : List ℕ)
    → (outcome strategy opening 0 moves ≢ HumanWins)
    × (outcome strategy opening 0 moves ≢ Draw)
    × (20 < length moves → outcome strategy opening 0 moves ≢ YourMove)
```

For any list of moves, of any length, legal or not: you haven't won, it isn't a draw, and by your 21st move the game is over. While the game goes on, a move into a full column, or anything that isn't a column, ends the run with "Not a legal move". If the machine ever picked a full column, that would count as a win for you. The third line is there so that the machine can't get away with not finishing: if all your moves are legal, it wins.

The contract of `main`, in [`game/src/main.rt`](game/src/main.rt), ties this to the program. The only thing it writes is the machine's moves and the outcome by those rules. When it exits, the status is 0 if it has written all of it, or 1 if a write failed. It reads only its first argument.

To know what is proved, read that file of rules, `main`'s contract, and the five messages at the top of `main.rt`. The rules take about 100 lines. You can skip the strategy that follows them, because the claim is that it works.

## How it works

The first player can always win this game, which James D. Allen and Victor Allis showed in 1988. This program does the first of these that it can:

1. Win right now.
2. If answering each of your moves on top of it, or in a paired column, is enough for the rest of the game, do that.
3. Win with at most three threats in a row, each of which you have to block.
4. Look the position up in a table of 135,585 entries.

The table came from a search ([`solver/search.cpp`](solver/search.cpp)) that nothing here has to trust. These are the main parts of the proof:

- [`Tree.antt`](game/proofs/Tree.antt) has the check for a table entry: after the machine's move, each of your moves leads to another entry, or to a win by one of the first three rules. The proof checker computes this for every entry, in the 2,048 parts in [`proofs/Check`](game/proofs/Check).
- [`OnTop.antt`](game/proofs/OnTop.antt) proves the second rule. It can go on until the board is full, so this is an argument about which cells each side gets, not a computation.
- [`Threats.antt`](game/proofs/Threats.antt) proves the third.
- [`Game.antt`](game/proofs/Game.antt) puts them together, for any list of moves.
- [`Search.antt`](game/proofs/Search.antt) proves the binary search in the table.

That the compiled program does what the rules say is what Rattle proves, function by function, down to the bytes.

## What you still have to trust

- **The rules** in `specs/Lib.antt`, and `main`'s contract. They're there to be read.
- **Rattle.** It is a research preview, and Anthropic says that it's neither maintained nor audited. [Its threat model](https://github.com/anthropics/rattle/blob/main/rattle/docs/THREAT_MODEL.md) lists what it trusts: the proof checker, the front end from source to its intermediate language, the model of x86 and Linux, and more. Bugs have been found in it since its release.
- **The compiler I ran.** It is the unofficial prebuilt [mikamika06/rattleup](https://github.com/mikamika06/rattleup), and I didn't bootstrap it. Its `rattle` binary has the same SHA-256 as the bootstraps that others reported in [an issue](https://github.com/anthropics/rattle/issues/13). I didn't check the rest of that archive in this way.
- **The page.** The board and the emulator that runs the program in your browser aren't proved.

A proved program can still stop early when the system has no memory for it. It then prints no outcome.

## Tests

None of this is needed for the proof. It is there to catch a wrong claim.

- [`test/every_position.cpp`](test/every_position.cpp) plays against the real executable on a real processor, with its own version of the rules. From each of the 2,171,544 positions that you can reach, it tries all seven columns. That is 15,200,809 runs, which cover 2,203,685,076 different games. The machine won them all, and the longest took 20 of your moves.
- The emulator gives the same output for the 152,008 of those runs that I compared.
- [`test/should_fail.sh`](test/should_fail.sh) makes small mistakes in the program, in the table and in the claim. Rattle refuses each of them.

## Check it yourself

You need x86-64 Linux and [Rattle](https://github.com/anthropics/rattle/blob/main/rattle/README.md#bootstrapping), built from source or from the archive above.

```
git clone https://github.com/UnknownHacker1/unbeatable && cd unbeatable
folder=$(mktemp -d)/unbeatable && cp -r game "$folder"
rattle-run --proved --build-only -o proved "$folder"
sha256sum proved site/unbeatable
```

The folder has to be called `unbeatable`, since that names the program. Both sums should be `fcb74da8b35fb8a318c83756a430b673cedbb1529d7b6ab25672ab2ae412b557`. It took about a minute and 2 GB of memory on my laptop.

To try every position, which starts the program about 15 million times and took about half an hour on my laptop, and to compare the emulator:

```
g++ -O2 -std=c++17 -pthread test/every_position.cpp -o every_position
./every_position ./proved sample.txt
cut -d' ' -f1 sample.txt > games.txt
node test/emulator.mjs site/tiny-x86.wasm site/unbeatable --file games.txt emulated.txt
cmp sample.txt emulated.txt
```

To build the emulator, which should give the same `tiny-x86.wasm` with the same version of Rust (1.94.0):

```
cd emulator && cargo build --release --lib --target wasm32-unknown-unknown
```

To write the table and the parts of the proof about it again:

```
g++ -O2 -std=c++17 solver/emit.cpp -o emit
./emit solver/strategy.txt game
```

## Credits

Made by [Abdelrahman Teima](https://github.com/UnknownHacker1) with Claude, which wrote most of the code and the proofs. Not affiliated with Anthropic. The code that prints the text comes from Rattle's `echo` example; see [NOTICE](NOTICE). [elf-in-browser](https://github.com/mikamika06/elf-in-browser) ran a Rattle program in a browser before this did. The way the solver looks at a position is from [Pascal Pons's explanation](http://blog.gamesolver.org). The code here is under the Apache License 2.0.
