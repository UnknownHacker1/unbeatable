//! `tiny-x86 PROGRAM MOVES` runs the program in the emulator. If the moves are
//! `-`, it reads one game per line and prints one reply per line.
use std::io::{BufRead, Write};

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let elf = std::fs::read(&args[0]).expect("can't read the program");
    let show = |moves: &str| match tiny_x86::run(&elf, &[b"unbeatable", moves.as_bytes()]) {
        Ok((code, text, steps)) => (format!("{code}|{}", String::from_utf8_lossy(&text).replace('\n', "|")), steps),
        Err(e) => (format!("ERROR {e}"), 0),
    };
    let mut out = std::io::BufWriter::new(std::io::stdout().lock());
    if args.get(1).is_some_and(|it| it == "-") {
        for line in std::io::stdin().lock().lines() { writeln!(out, "{}", show(line.unwrap().trim_end()).0).unwrap(); }
    } else {
        let (text, steps) = show(args.get(1).map_or("", |it| it));
        writeln!(out, "{text} ({steps} steps)").unwrap();
    }
}
