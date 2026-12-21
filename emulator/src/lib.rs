//! A small x86-64 Linux user-mode emulator, just large enough to run one
//! program. It is NOT verified. An instruction or system call that it doesn't
//! know stops it with an error, so it never guesses.

use std::collections::HashMap;

const PAGE: u64 = 4096;
type Res<T> = Result<T, String>;
type Page = Box<[u8; PAGE as usize]>;

#[derive(Default, Clone, Copy)]
struct Flags { cf: bool, zf: bool, sf: bool, of: bool, pf: bool }

pub struct Machine {
    r: [u64; 16],
    rip: u64,
    f: Flags,
    v: [[u64; 4]; 16],
    fs: u64,
    pages: Vec<Page>,
    index: HashMap<u64, usize>,
    recent: [(u64, usize); 64], // page numbers, and where those pages are
    mapped: Vec<(u64, u64)>,
    next_map: u64,
    pub out: Vec<u8>,
    pub exit: Option<i32>,
    pub steps: u64,
}

struct Ins { rex: u8, opsize: bool, rep: u8, fs: bool, next: u64 }
#[derive(Clone, Copy)]
enum Place { Reg(usize), Mem(u64) }

fn mask(size: u32) -> u64 { if size == 8 { !0 } else { (1u64 << (size * 8)) - 1 } }
fn sign(x: u64, size: u32) -> u64 { let s = 64 - size * 8; (((x << s) as i64) >> s) as u64 }
fn top(x: u64, size: u32) -> bool { x >> (size * 8 - 1) & 1 == 1 }

impl Machine {
    /// Loads a static position-independent executable, with these arguments.
    pub fn new(elf: &[u8], args: &[&[u8]]) -> Res<Machine> {
        let mut m = Machine {
            r: [0; 16], rip: 0, f: Flags::default(), v: [[0; 4]; 16], fs: 0,
            pages: vec![], index: HashMap::new(), recent: [(!0, 0); 64],
            mapped: vec![], next_map: 0x7000_0000_0000, out: vec![], exit: None, steps: 0,
        };
        let g = |at: usize, n: usize| -> Res<u64> {
            let b = elf.get(at..at + n).ok_or("the file is too short")?;
            Ok(b.iter().rev().fold(0, |a, &x| a << 8 | x as u64))
        };
        if elf.get(..5) != Some(b"\x7fELF\x02") || g(18, 2)? != 62 { return Err("not an x86-64 ELF file".into()); }
        let base = if g(16, 2)? == 3 { 0x7fff_f000_0000 } else { 0 };
        let (phoff, phnum) = (g(32, 8)?, g(56, 2)?);
        for i in 0..phnum {
            let p = (phoff + i * 56) as usize;
            if g(p, 4)? != 1 { continue; }
            let (off, va, fs, ms) = (g(p + 8, 8)?, g(p + 16, 8)?, g(p + 32, 8)?, g(p + 40, 8)?);
            m.map(base + va, ms);
            m.put(base + va, elf.get(off as usize..(off + fs) as usize).ok_or("the file is too short")?)?;
        }
        let stack = 0x7fff_ff00_0000u64;
        m.map(stack - (8 << 20), 8 << 20);
        let mut sp = stack - 256;
        let mut words = vec![args.len() as u64];
        // As Linux does it, the arguments' text is in order, and then the program's name.
        if let Some(a) = args.first() { sp -= a.len() as u64 + 1; m.put(sp, a)?; }
        for a in args.iter().rev() { sp -= a.len() as u64 + 1; m.put(sp, a)?; words.insert(1, sp); }
        sp -= 32;
        let random = sp;
        m.put(sp, b"not random: this is an emulator.")?;
        words.extend([0, 0]);
        // PHDR, PHENT, PHNUM, PAGESZ, BASE, ENTRY, four ids, SECURE, RANDOM, HWCAP2, NULL
        for (k, val) in [
            (3, base + phoff), (4, 56), (5, phnum), (6, PAGE), (7, 0), (9, base + g(24, 8)?), (11, 1000),
            (12, 1000), (13, 1000), (14, 1000), (23, 0), (25, random), (26, 0), (0, 0),
        ] { words.extend([k, val]); }
        sp = (sp - 8 * words.len() as u64) & !15;
        for (i, w) in words.iter().enumerate() { m.store(sp + 8 * i as u64, 8, *w)?; }
        m.r[4] = sp;
        m.rip = base + g(24, 8)?;
        Ok(m)
    }

    fn map(&mut self, at: u64, len: u64) {
        self.mapped.push((at & !(PAGE - 1), (at + len + PAGE - 1) & !(PAGE - 1)));
    }
    #[inline(always)]
    fn page(&mut self, at: u64) -> Res<&mut [u8; PAGE as usize]> {
        let k = at / PAGE;
        let (key, n) = self.recent[k as usize % 64];
        if key == k { return Ok(&mut self.pages[n]); }
        self.find(at)
    }
    fn find(&mut self, at: u64) -> Res<&mut [u8; PAGE as usize]> {
        let k = at / PAGE;
        let n = match self.index.get(&k) {
            Some(&n) => n,
            None => {
                if !self.mapped.iter().any(|&(a, b)| a <= at && at < b) {
                    return Err(format!("no memory at {at:#x}, rip {:#x}", self.rip));
                }
                self.pages.push(Box::new([0; PAGE as usize]));
                self.index.insert(k, self.pages.len() - 1);
                self.pages.len() - 1
            }
        };
        self.recent[k as usize % 64] = (k, n);
        Ok(&mut self.pages[n])
    }
    fn put(&mut self, mut at: u64, mut bytes: &[u8]) -> Res<()> {
        while !bytes.is_empty() {
            let o = (at % PAGE) as usize;
            let n = bytes.len().min(PAGE as usize - o);
            self.page(at)?[o..o + n].copy_from_slice(&bytes[..n]);
            at += n as u64;
            bytes = &bytes[n..];
        }
        Ok(())
    }
    fn load(&mut self, at: u64, size: u32) -> Res<u64> {
        let o = (at % PAGE) as usize;
        if o + 8 <= PAGE as usize {
            let p = self.page(at)?;
            return Ok(u64::from_le_bytes(p[o..o + 8].try_into().unwrap()) & mask(size));
        }
        let mut x = 0;
        for i in 0..size as u64 { let a = at + i; x |= (self.page(a)?[(a % PAGE) as usize] as u64) << (8 * i); }
        Ok(x)
    }
    fn store(&mut self, at: u64, size: u32, x: u64) -> Res<()> {
        let o = (at % PAGE) as usize;
        if o + 8 > PAGE as usize { return self.put(at, &x.to_le_bytes()[..size as usize]); }
        let p: &mut [u8; 8] = (&mut self.page(at)?[o..o + 8]).try_into().unwrap();
        let keep = mask(size);
        *p = (u64::from_le_bytes(*p) & !keep | x & keep).to_le_bytes();
        Ok(())
    }
    fn fetch(&mut self, i: &mut Ins, size: u32) -> Res<u64> { let x = self.load(i.next, size)?; i.next += size as u64; Ok(x) }
    fn fetch_signed(&mut self, i: &mut Ins, size: u32) -> Res<u64> { Ok(sign(self.fetch(i, size)?, size)) }

    /// `imm` is how many bytes of the instruction follow, for addresses relative to its end.
    fn modrm(&mut self, i: &mut Ins, imm: u32) -> Res<(usize, Place)> {
        let b = self.fetch(i, 1)?;
        let (md, reg, rm) = (b >> 6, (b >> 3 & 7) as usize | (i.rex as usize & 4) << 1, (b & 7) as usize);
        let high = (i.rex as usize & 1) << 3;
        if md == 3 { return Ok((reg, Place::Reg(rm | high))); }
        let mut at = 0u64;
        if rm == 4 {
            let s = self.fetch(i, 1)?;
            let (scale, idx, bs) = (s >> 6, (s >> 3 & 7) as usize | (i.rex as usize & 2) << 2, (s & 7) as usize);
            if idx != 4 { at = self.r[idx] << scale; }
            at = at.wrapping_add(if bs == 5 && md == 0 { self.fetch_signed(i, 4)? } else { self.r[bs | high] });
        } else if rm == 5 && md == 0 {
            let d = self.fetch_signed(i, 4)?;
            at = i.next.wrapping_add(imm as u64).wrapping_add(d);
        } else {
            at = self.r[rm | high];
        }
        if md == 1 { at = at.wrapping_add(self.fetch_signed(i, 1)?); }
        if md == 2 { at = at.wrapping_add(self.fetch_signed(i, 4)?); }
        if i.fs { at = at.wrapping_add(self.fs); }
        Ok((reg, Place::Mem(at)))
    }
    fn getr(&self, i: &Ins, n: usize, size: u32) -> u64 {
        if size == 1 && i.rex == 0 && (4..8).contains(&n) { return self.r[n - 4] >> 8 & 255; }
        self.r[n] & mask(size)
    }
    fn setr(&mut self, i: &Ins, n: usize, size: u32, x: u64) {
        match size {
            8 => self.r[n] = x,
            4 => self.r[n] = x & mask(4),
            1 if i.rex == 0 && (4..8).contains(&n) => self.r[n - 4] = self.r[n - 4] & !0xff00 | (x & 255) << 8,
            _ => self.r[n] = self.r[n] & !mask(size) | x & mask(size),
        }
    }
    fn get(&mut self, i: &Ins, p: Place, size: u32) -> Res<u64> {
        match p { Place::Reg(n) => Ok(self.getr(i, n, size)), Place::Mem(a) => self.load(a, size) }
    }
    fn set(&mut self, i: &Ins, p: Place, size: u32, x: u64) -> Res<()> {
        match p { Place::Reg(n) => { self.setr(i, n, size, x); Ok(()) } Place::Mem(a) => self.store(a, size, x) }
    }
    fn result(&mut self, x: u64, size: u32) {
        self.f.zf = x == 0;
        self.f.sf = top(x, size);
        self.f.pf = (x as u8).count_ones() % 2 == 0;
    }
    /// 0 add, 1 or, 2 adc, 3 sbb, 4 and, 5 sub, 6 xor, 7 cmp.
    fn alu(&mut self, op: u8, a: u64, b: u64, size: u32) -> u64 {
        let (a, b) = (a & mask(size), b & mask(size));
        let c = (self.f.cf && (op == 2 || op == 3)) as u64;
        let x = match op {
            0 | 2 => {
                let w = a as u128 + b as u128 + c as u128;
                let x = w as u64 & mask(size);
                self.f.cf = w >> (size * 8) != 0;
                self.f.of = top((a ^ x) & (b ^ x), size);
                x
            }
            3 | 5 | 7 => {
                let x = a.wrapping_sub(b).wrapping_sub(c) & mask(size);
                self.f.cf = (a as u128) < b as u128 + c as u128;
                self.f.of = top((a ^ b) & (a ^ x), size);
                x
            }
            _ => {
                self.f.cf = false;
                self.f.of = false;
                match op { 1 => a | b, 4 => a & b, _ => a ^ b }
            }
        };
        self.result(x, size);
        x
    }
    fn cond(&self, c: u8) -> bool {
        let f = &self.f;
        let x = match c >> 1 & 7 {
            0 => f.of, 1 => f.cf, 2 => f.zf, 3 => f.cf || f.zf, 4 => f.sf, 5 => f.pf, 6 => f.sf != f.of,
            _ => f.zf || f.sf != f.of,
        };
        x != (c & 1 == 1)
    }
    fn shift(&mut self, op: u8, a: u64, n: u32, size: u32) -> Res<u64> {
        let (bits, a, n) = (size * 8, a & mask(size), n & if size == 8 { 63 } else { 31 });
        if n == 0 { return Ok(a); }
        let k = n % bits;
        let x = match op {
            0 => { let x = if k == 0 { a } else { (a << k | a >> (bits - k)) & mask(size) }; self.f.cf = x & 1 == 1; return Ok(x); }
            1 => { let x = if k == 0 { a } else { (a >> k | a << (bits - k)) & mask(size) }; self.f.cf = top(x, size); return Ok(x); }
            4 | 6 => {
                let w = (a as u128) << n;
                let x = w as u64 & mask(size);
                self.f.cf = w >> bits & 1 == 1;
                self.f.of = top(x, size) != self.f.cf;
                x
            }
            5 => { self.f.cf = n <= bits && a >> (n - 1) & 1 == 1; self.f.of = top(a, size); if n >= bits { 0 } else { a >> n } }
            7 => {
                let s = sign(a, size) as i64;
                self.f.cf = s >> (n - 1) & 1 == 1;
                self.f.of = false;
                (s >> n) as u64 & mask(size)
            }
            _ => return Err(format!("rcl or rcr at {:#x}", self.rip)),
        };
        self.result(x, size);
        Ok(x)
    }
    fn imul(&mut self, a: u64, b: u64, size: u32) -> u64 {
        let w = sign(a, size) as i64 as i128 * sign(b, size) as i64 as i128;
        let x = w as u64 & mask(size);
        self.f.cf = sign(x, size) as i64 as i128 != w;
        self.f.of = self.f.cf;
        x
    }
    fn push(&mut self, x: u64) -> Res<()> { self.r[4] = self.r[4].wrapping_sub(8); self.store(self.r[4], 8, x) }
    fn pop(&mut self) -> Res<u64> { let x = self.load(self.r[4], 8)?; self.r[4] = self.r[4].wrapping_add(8); Ok(x) }
    fn unknown(&self, what: String) -> Res<()> { Err(format!("unknown instruction {what} at {:#x}", self.rip)) }

    /// Runs until the program exits.
    pub fn run(&mut self, limit: u64) -> Res<i32> {
        loop {
            if let Some(code) = self.exit { return Ok(code); }
            if self.steps >= limit { return Err("too many steps".into()); }
            self.steps += 1;
            self.step()?;
        }
    }

    fn step(&mut self) -> Res<()> {
        let mut i = Ins { rex: 0, opsize: false, rep: 0, fs: false, next: self.rip };
        let mut op;
        loop {
            op = self.fetch(&mut i, 1)? as u8;
            match op {
                0x66 => i.opsize = true,
                0xf2 | 0xf3 => i.rep = op,
                0x64 => i.fs = true,
                0xf0 | 0x2e | 0x3e => {} // there is one thread, so a lock needs nothing
                _ => break,
            }
        }
        if op & 0xf0 == 0x40 { i.rex = op; op = self.fetch(&mut i, 1)? as u8; }
        let wide = if i.rex & 8 != 0 { 8 } else if i.opsize { 2 } else { 4 };
        let size = if op & 1 == 0 { 1 } else { wide };
        let imm = if size == 1 { 1 } else if wide == 2 { 2 } else { 4 };
        let low = (op & 7) as usize | (i.rex as usize & 1) << 3;
        match op {
            0x00..=0x3f if op & 7 < 6 => {
                let k = op >> 3;
                if op & 7 >= 4 {
                    let b = self.fetch_signed(&mut i, imm)?;
                    let x = self.alu(k, self.getr(&i, 0, size), b, size);
                    if k != 7 { self.setr(&i, 0, size, x); }
                } else {
                    let (reg, rm) = self.modrm(&mut i, 0)?;
                    let (a, b) = (self.get(&i, rm, size)?, self.getr(&i, reg, size));
                    if op & 2 == 0 {
                        let x = self.alu(k, a, b, size);
                        if k != 7 { self.set(&i, rm, size, x)?; }
                    } else {
                        let x = self.alu(k, b, a, size);
                        if k != 7 { self.setr(&i, reg, size, x); }
                    }
                }
            }
            0x0f => return self.two_byte(i, wide),
            0x50..=0x57 => { let x = self.r[low]; self.push(x)?; }
            0x58..=0x5f => { let x = self.pop()?; self.r[low] = x; }
            0x63 => { let (reg, rm) = self.modrm(&mut i, 0)?; let x = sign(self.get(&i, rm, 4)?, 4); self.setr(&i, reg, wide, x); }
            0x68 => { let x = self.fetch_signed(&mut i, 4)?; self.push(x)?; }
            0x6a => { let x = self.fetch_signed(&mut i, 1)?; self.push(x)?; }
            0x69 | 0x6b => {
                let n = if op == 0x6b { 1 } else { imm };
                let (reg, rm) = self.modrm(&mut i, n)?;
                let (a, b) = (self.get(&i, rm, wide)?, self.fetch_signed(&mut i, n)?);
                let x = self.imul(a, b, wide);
                self.setr(&i, reg, wide, x);
            }
            0x70..=0x7f => { let d = self.fetch_signed(&mut i, 1)?; if self.cond(op) { i.next = i.next.wrapping_add(d); } }
            0x80 | 0x81 | 0x83 => {
                let n = if op == 0x83 { 1 } else { imm };
                let (k, rm) = self.modrm(&mut i, n)?;
                let (a, b) = (self.get(&i, rm, size)?, self.fetch_signed(&mut i, n)?);
                let x = self.alu(k as u8 & 7, a, b, size);
                if k & 7 != 7 { self.set(&i, rm, size, x)?; }
            }
            0x84 | 0x85 => { let (reg, rm) = self.modrm(&mut i, 0)?; let a = self.get(&i, rm, size)?; self.alu(4, a, self.getr(&i, reg, size), size); }
            0x86 | 0x87 => {
                let (reg, rm) = self.modrm(&mut i, 0)?;
                let (a, b) = (self.get(&i, rm, size)?, self.getr(&i, reg, size));
                self.set(&i, rm, size, b)?;
                self.setr(&i, reg, size, a);
            }
            0x88 | 0x89 => { let (reg, rm) = self.modrm(&mut i, 0)?; let x = self.getr(&i, reg, size); self.set(&i, rm, size, x)?; }
            0x8a | 0x8b => { let (reg, rm) = self.modrm(&mut i, 0)?; let x = self.get(&i, rm, size)?; self.setr(&i, reg, size, x); }
            0x8d => { i.fs = false; if let (reg, Place::Mem(a)) = self.modrm(&mut i, 0)? { self.setr(&i, reg, wide, a); } }
            0x90 => {}
            0x98 => { let x = sign(self.getr(&i, 0, wide / 2), wide / 2); self.setr(&i, 0, wide, x); }
            0x99 => { let x = if top(self.getr(&i, 0, wide), wide) { !0 } else { 0 }; self.setr(&i, 2, wide, x); }
            0xa8 | 0xa9 => { let b = self.fetch_signed(&mut i, imm)?; self.alu(4, self.getr(&i, 0, size), b, size); }
            0xa4 | 0xa5 | 0xaa | 0xab => {
                let n = if i.rep == 0 { 1 } else { self.r[1] };
                for _ in 0..n {
                    let mut x = self.r[0];
                    if op < 0xa8 { x = self.load(self.r[6], size)?; self.r[6] += size as u64; }
                    self.store(self.r[7], size, x)?;
                    self.r[7] += size as u64;
                }
                if i.rep != 0 { self.r[1] = 0; }
            }
            0xb0..=0xb7 => { let x = self.fetch(&mut i, 1)?; self.setr(&i, low, 1, x); }
            0xb8..=0xbf => { let x = self.fetch(&mut i, wide)?; self.setr(&i, low, wide, x); }
            0xc0 | 0xc1 | 0xd0..=0xd3 => {
                let (k, rm) = self.modrm(&mut i, (op < 0xd0) as u32)?;
                let n = if op < 0xd0 { self.fetch(&mut i, 1)? } else if op & 2 != 0 { self.r[1] & 255 } else { 1 };
                let a = self.get(&i, rm, size)?;
                let x = self.shift(k as u8 & 7, a, n as u32, size)?;
                self.set(&i, rm, size, x)?;
            }
            0xc3 => i.next = self.pop()?,
            0xc4 | 0xc5 => return self.vex(i, op),
            0xc6 | 0xc7 => { let (_, rm) = self.modrm(&mut i, imm)?; let x = self.fetch_signed(&mut i, imm)?; self.set(&i, rm, size, x)?; }
            0xc9 => { self.r[4] = self.r[5]; self.r[5] = self.pop()?; }
            0xe8 => { let d = self.fetch_signed(&mut i, 4)?; self.push(i.next)?; i.next = i.next.wrapping_add(d); }
            0xe9 => { let d = self.fetch_signed(&mut i, 4)?; i.next = i.next.wrapping_add(d); }
            0xeb => { let d = self.fetch_signed(&mut i, 1)?; i.next = i.next.wrapping_add(d); }
            0xf6 | 0xf7 => {
                let k = self.load(i.next, 1)? >> 3 & 7;
                let n = if k < 2 { imm } else { 0 };
                let (_, rm) = self.modrm(&mut i, n)?;
                let a = self.get(&i, rm, size)?;
                match k {
                    0 | 1 => { let b = self.fetch_signed(&mut i, n)?; self.alu(4, a, b, size); }
                    2 => self.set(&i, rm, size, !a)?,
                    3 => { let x = self.alu(5, 0, a, size); self.set(&i, rm, size, x)?; }
                    4 | 5 if size > 1 => {
                        let b = self.getr(&i, 0, size);
                        let w = if k == 4 { a as u128 * b as u128 } else { (sign(a, size) as i64 as i128 * sign(b, size) as i64 as i128) as u128 };
                        let (lo, hi) = (w as u64 & mask(size), (w >> (size * 8)) as u64 & mask(size));
                        self.setr(&i, 0, size, lo);
                        self.setr(&i, 2, size, hi);
                        self.f.cf = hi != if k == 5 && top(lo, size) { mask(size) } else { 0 };
                        self.f.of = self.f.cf;
                    }
                    6 if size > 1 => {
                        let w = (self.getr(&i, 2, size) as u128) << (size * 8) | self.getr(&i, 0, size) as u128;
                        if a == 0 || w / a as u128 > mask(size) as u128 { return Err("divide error".into()); }
                        self.setr(&i, 0, size, (w / a as u128) as u64);
                        self.setr(&i, 2, size, (w % a as u128) as u64);
                    }
                    _ => return self.unknown(format!("{op:02x} /{k}")),
                }
            }
            0xfe | 0xff => {
                let (k, rm) = self.modrm(&mut i, 0)?;
                match k & 7 {
                    0 | 1 => {
                        let (a, cf) = (self.get(&i, rm, size)?, self.f.cf);
                        let x = self.alu(if k & 7 == 0 { 0 } else { 5 }, a, 1, size);
                        self.f.cf = cf;
                        self.set(&i, rm, size, x)?;
                    }
                    2 => { let x = self.get(&i, rm, 8)?; self.push(i.next)?; i.next = x; }
                    4 => i.next = self.get(&i, rm, 8)?,
                    6 => { let x = self.get(&i, rm, 8)?; self.push(x)?; }
                    k => return self.unknown(format!("{op:02x} /{k}")),
                }
            }
            _ => return self.unknown(format!("{op:02x}")),
        }
        self.rip = i.next;
        Ok(())
    }

    fn two_byte(&mut self, mut i: Ins, wide: u32) -> Res<()> {
        let op = self.fetch(&mut i, 1)? as u8;
        let size = if op & 1 == 0 { 1 } else { wide };
        match op {
            0x05 => { self.rip = i.next; self.r[1] = i.next; self.r[11] = 0x202; return self.syscall(); }
            0x1e | 0x1f | 0x18 | 0x0d => { self.modrm(&mut i, 0)?; }
            0x40..=0x4f => {
                let (reg, rm) = self.modrm(&mut i, 0)?;
                let mut x = self.get(&i, rm, wide)?;
                if !self.cond(op) { x = self.getr(&i, reg, wide); }
                self.setr(&i, reg, wide, x);
            }
            0x80..=0x8f => { let d = self.fetch_signed(&mut i, 4)?; if self.cond(op) { i.next = i.next.wrapping_add(d); } }
            0x90..=0x9f => { let (_, rm) = self.modrm(&mut i, 0)?; let x = self.cond(op) as u64; self.set(&i, rm, 1, x)?; }
            0xa3 | 0xab | 0xb3 | 0xbb | 0xba => {
                let (reg, mut rm) = self.modrm(&mut i, (op == 0xba) as u32)?;
                let (n, k) = if op == 0xba { (self.fetch(&mut i, 1)?, reg as u8 & 3) } else { (self.getr(&i, reg, wide), op >> 3 & 3) };
                let bits = wide as u64 * 8;
                if let (Place::Mem(a), true) = (rm, op != 0xba) {
                    rm = Place::Mem(a.wrapping_add(((sign(n, wide) as i64).div_euclid(bits as i64) * wide as i64) as u64));
                }
                let (a, bit) = (self.get(&i, rm, wide)?, 1 << (n % bits));
                self.f.cf = a & bit != 0;
                match k { 0 => {} 1 => self.set(&i, rm, wide, a | bit)?, 2 => self.set(&i, rm, wide, a & !bit)?, _ => self.set(&i, rm, wide, a ^ bit)? }
            }
            0xaf => { let (reg, rm) = self.modrm(&mut i, 0)?; let a = self.get(&i, rm, wide)?; let x = self.imul(a, self.getr(&i, reg, wide), wide); self.setr(&i, reg, wide, x); }
            0xb0 | 0xb1 => {
                let (reg, rm) = self.modrm(&mut i, 0)?;
                let a = self.get(&i, rm, size)?;
                self.alu(7, self.getr(&i, 0, size), a, size);
                if self.f.zf { let x = self.getr(&i, reg, size); self.set(&i, rm, size, x)?; } else { self.setr(&i, 0, size, a); }
            }
            0xb6 | 0xb7 | 0xbe | 0xbf => {
                let n = if op & 1 == 0 { 1 } else { 2 };
                let (reg, rm) = self.modrm(&mut i, 0)?;
                let x = self.get(&i, rm, n)?;
                self.setr(&i, reg, wide, if op < 0xb8 { x } else { sign(x, n) });
            }
            0xb8 if i.rep == 0xf3 => {
                let (reg, rm) = self.modrm(&mut i, 0)?;
                let x = self.get(&i, rm, wide)?.count_ones() as u64;
                self.f = Flags { zf: x == 0, ..Flags::default() };
                self.setr(&i, reg, wide, x);
            }
            0xbc | 0xbd => {
                let (reg, rm) = self.modrm(&mut i, 0)?;
                let (a, bits) = (self.get(&i, rm, wide)?, wide * 8);
                if i.rep == 0xf3 {
                    let x = if op == 0xbd { a.leading_zeros() - (64 - bits) } else if a == 0 { bits } else { a.trailing_zeros() };
                    self.f.cf = a == 0;
                    self.f.zf = x == 0;
                    self.setr(&i, reg, wide, x as u64);
                } else {
                    self.f.zf = a == 0;
                    if a != 0 { self.setr(&i, reg, wide, if op == 0xbc { a.trailing_zeros() } else { 63 - a.leading_zeros() } as u64); }
                }
            }
            0xc0 | 0xc1 => {
                let (reg, rm) = self.modrm(&mut i, 0)?;
                let a = self.get(&i, rm, size)?;
                let x = self.alu(0, a, self.getr(&i, reg, size), size);
                self.setr(&i, reg, size, a);
                self.set(&i, rm, size, x)?;
            }
            0xc8..=0xcf => {
                let n = (op & 7) as usize | (i.rex as usize & 1) << 3;
                self.r[n] = if wide == 8 { self.r[n].swap_bytes() } else { (self.r[n] as u32).swap_bytes() as u64 };
            }
            _ => return self.unknown(format!("0f {op:02x}")),
        }
        self.rip = i.next;
        Ok(())
    }

    fn getv(&mut self, p: Place, words: usize) -> Res<[u64; 4]> {
        let mut x = [0; 4];
        for k in 0..words { x[k] = match p { Place::Reg(n) => self.v[n][k], Place::Mem(a) => self.load(a + 8 * k as u64, 8)? }; }
        Ok(x)
    }
    fn each(&mut self, a: usize, b: Place, words: usize, f: impl Fn(u64, u64) -> u64) -> Res<[u64; 4]> {
        let (a, b) = (self.getv(Place::Reg(a), words)?, self.getv(b, words)?);
        let mut x = [0; 4];
        for k in 0..words { x[k] = f(a[k], b[k]); }
        Ok(x)
    }
    fn vex(&mut self, mut i: Ins, op: u8) -> Res<()> {
        let b1 = self.fetch(&mut i, 1)? as u8;
        let (mut map, mut b2) = (1, b1);
        i.rex = 0x40 | (!b1 >> 5 & 4);
        if op == 0xc4 {
            map = b1 & 31;
            i.rex |= !b1 >> 5 & 3;
            b2 = self.fetch(&mut i, 1)? as u8;
            i.rex |= b2 >> 4 & 8;
        }
        let (vv, words, pp) = ((!b2 >> 3 & 15) as usize, if b2 & 4 != 0 { 4 } else { 2 }, b2 & 3);
        let w = if i.rex & 8 != 0 { 8 } else { 4 };
        let op = self.fetch(&mut i, 1)? as u8;
        let what = format!("vex {map} {pp} {op:02x}");
        if (map, op) == (1, 0x77) {
            for v in &mut self.v { v[2] = 0; v[3] = 0; if words == 4 { *v = [0; 4]; } }
            self.rip = i.next;
            return Ok(());
        }
        let (reg, rm) = self.modrm(&mut i, (map == 3) as u32)?;
        match (map, pp, op) {
            (1, 0 | 1, 0x10 | 0x28) | (1, 1 | 2, 0x6f) => self.v[reg] = self.getv(rm, words)?,
            (1, 0 | 1, 0x11 | 0x29) | (1, 1 | 2, 0x7f) | (1, 1, 0xe7) => {
                let x = self.getv(Place::Reg(reg), words)?;
                match rm { Place::Reg(n) => self.v[n] = x, Place::Mem(a) => for k in 0..words { self.store(a + 8 * k as u64, 8, x[k])?; } }
            }
            (1, 2 | 3, 0x10) => match rm { Place::Mem(a) => self.v[reg] = [self.load(a, if pp == 3 { 8 } else { 4 })?, 0, 0, 0], _ => return self.unknown(what) },
            (1, 2 | 3, 0x11) => match rm { Place::Mem(a) => self.store(a, if pp == 3 { 8 } else { 4 }, self.v[reg][0])?, _ => return self.unknown(what) },
            (1, 1, 0x6e) => { let x = self.get(&i, rm, w)?; self.v[reg] = [x, 0, 0, 0]; }
            (1, 1, 0x7e) => { let x = self.v[reg][0]; self.set(&i, rm, w, x)?; }
            (1, 2, 0x7e) => { let x = match rm { Place::Reg(n) => self.v[n][0], Place::Mem(a) => self.load(a, 8)? }; self.v[reg] = [x, 0, 0, 0]; }
            (1, 1, 0xd6) => { let x = self.v[reg][0]; match rm { Place::Reg(n) => self.v[n] = [x, 0, 0, 0], Place::Mem(a) => self.store(a, 8, x)? } }
            (1, 0 | 1, 0x54) | (1, 1, 0xdb) => self.v[reg] = self.each(vv, rm, words, |a, b| a & b)?,
            (1, 0 | 1, 0x55) | (1, 1, 0xdf) => self.v[reg] = self.each(vv, rm, words, |a, b| !a & b)?,
            (1, 0 | 1, 0x56) | (1, 1, 0xeb) => self.v[reg] = self.each(vv, rm, words, |a, b| a | b)?,
            (1, 0 | 1, 0x57) | (1, 1, 0xef) => self.v[reg] = self.each(vv, rm, words, |a, b| a ^ b)?,
            (1, 1, 0xd4) => self.v[reg] = self.each(vv, rm, words, |a, b| a.wrapping_add(b))?,
            (1, 1, 0x74 | 0x75 | 0x76) | (2, 1, 0x29) => {
                let n = if map == 2 { 8 } else { 1 << (op - 0x74) };
                self.v[reg] = self.each(vv, rm, words, |a, b| {
                    (0..64).step_by(n as usize * 8).filter(|s| (a ^ b) >> s & mask(n) == 0).fold(0, |x, s| x | mask(n) << s)
                })?;
            }
            (1, 1, 0xd7) => {
                let a = self.getv(rm, words)?;
                self.r[reg] = (0..8 * words).map(|k| (a[k / 8] >> (8 * (k % 8) + 7) & 1) << k).sum();
            }
            (1, 1, 0x50) => { let a = self.getv(rm, words)?; self.r[reg] = (0..words).map(|k| (a[k] >> 63) << k).sum(); }
            (1, 1, 0x6c) => { let (a, b) = (self.getv(Place::Reg(vv), words)?, self.getv(rm, words)?); self.v[reg] = [a[0], b[0], a[2], b[2]]; }
            (2, 1, 0x58 | 0x59 | 0x78 | 0x79) => {
                let n = match op { 0x58 => 4, 0x59 => 8, 0x78 => 1, _ => 2 };
                let mut x = match rm { Place::Reg(r) => self.v[r][0], Place::Mem(a) => self.load(a, n)? } & mask(n);
                let mut s = n * 8;
                while s < 64 { x |= x << s; s *= 2; }
                self.v[reg] = [x; 4];
                self.v[reg][words..].fill(0);
            }
            (2, 0, 0xf2) => { let b = self.get(&i, rm, w)?; let x = self.alu(4, !self.r[vv], b, w); self.setr(&i, reg, w, x); }
            (2, 0, 0xf3) => {
                let a = self.get(&i, rm, w)?;
                let (x, c) = match reg & 7 {
                    1 => (a & a.wrapping_sub(1), a == 0),
                    2 => (a ^ a.wrapping_sub(1), a == 0),
                    3 => (a & a.wrapping_neg(), a != 0),
                    _ => return self.unknown(what),
                };
                let x = self.alu(4, x, x, w);
                self.f.cf = c;
                self.setr(&i, vv, w, x);
            }
            (2, 1 | 2 | 3, 0xf7) => {
                let (a, n) = (self.get(&i, rm, w)?, self.r[vv] & (w as u64 * 8 - 1));
                self.setr(&i, reg, w, match pp { 1 => a << n, 3 => a >> n, _ => (sign(a, w) as i64 >> n) as u64 });
            }
            (2, 3, 0xf6) => {
                let x = self.get(&i, rm, w)? as u128 * self.getr(&i, 2, w) as u128;
                self.setr(&i, vv, w, x as u64);
                self.setr(&i, reg, w, (x >> (w * 8)) as u64);
            }
            (3, 3, 0xf0) => {
                let a = self.get(&i, rm, w)?;
                let n = self.fetch(&mut i, 1)? as u32;
                self.setr(&i, reg, w, if w == 8 { a.rotate_right(n) } else { (a as u32).rotate_right(n) as u64 });
            }
            _ => return self.unknown(what),
        }
        self.rip = i.next;
        Ok(())
    }

    fn syscall(&mut self) -> Res<()> {
        let (a, b, c) = (self.r[7], self.r[6], self.r[2]);
        self.r[0] = match self.r[0] {
            1 if a == 1 || a == 2 => { for k in 0..c { let x = self.load(b + k, 1)?; self.out.push(x as u8); } c }
            9 if self.r[8] as i32 == -1 => { // mmap of fresh memory
                let len = (b + PAGE - 1) & !(PAGE - 1);
                self.next_map -= len + PAGE;
                self.map(self.next_map, len);
                self.next_map
            }
            10 | 11 | 28 => 0,       // mprotect, munmap, madvise
            // sigprocmask. Rattle's startup finds the end of the stack by passing an
            // action that doesn't exist: it is told whether the address was readable.
            14 => if b != 0 && self.load(b, 8).is_err() { -14i64 as u64 } else if b != 0 && a > 2 { -22i64 as u64 } else { 0 },
            13 | 131 => 0,           // other signal calls, and no signal ever comes
            97 => { // getrlimit: 8 MiB of stack, and no other limit
                self.store(b, 8, if a == 3 { 8 << 20 } else { !0 })?;
                self.store(b + 8, 8, !0)?;
                0
            }
            99 => { // sysinfo: 1 GiB of memory, all free
                self.put(a, &[0; 112])?;
                self.store(a + 32, 8, 1 << 30)?;
                self.store(a + 40, 8, 1 << 30)?;
                self.store(a + 104, 4, 1)?;
                0
            }
            158 if a == 0x1002 => { self.fs = b; 0 } // arch_prctl, for thread locals
            186 | 218 => 1,          // gettid, set_tid_address
            60 | 231 => { self.exit = Some(a as i32); 0 }
            n => return Err(format!("unknown system call {n} ({a:#x}, {b:#x}, {c:#x})")),
        };
        Ok(())
    }
}

/// Runs the program, and gives its exit status, what it wrote and its steps.
pub fn run(elf: &[u8], args: &[&[u8]]) -> Res<(i32, Vec<u8>, u64)> {
    let mut m = Machine::new(elf, args)?;
    let code = m.run(400_000_000)?;
    Ok((code, m.out, m.steps))
}

// For the page. It writes the file and the moves into memory, calls `go`, and
// reads the reply.
static mut REPLY: Vec<u8> = Vec::new();
static mut STEPS: u64 = 0;

#[no_mangle]
pub extern "C" fn room(size: usize) -> *mut u8 {
    let mut v = Vec::<u8>::with_capacity(size.max(1));
    let p = v.as_mut_ptr();
    std::mem::forget(v);
    p
}
/// # Safety
/// Both ranges have to come from `room`.
#[no_mangle]
pub unsafe extern "C" fn go(elf: *const u8, elf_len: usize, moves: *const u8, moves_len: usize) -> i32 {
    let (elf, moves) = (std::slice::from_raw_parts(elf, elf_len), std::slice::from_raw_parts(moves, moves_len));
    let (code, text, steps) = match run(elf, &[b"unbeatable", moves]) {
        Ok(it) => it,
        Err(e) => (-1, e.into_bytes(), 0),
    };
    *&raw mut REPLY = text;
    STEPS = steps;
    code
}
#[no_mangle]
pub extern "C" fn reply() -> *const u8 { unsafe { (*&raw const REPLY).as_ptr() } }
#[no_mangle]
pub extern "C" fn reply_len() -> usize { unsafe { (*&raw const REPLY).len() } }
#[no_mangle]
pub extern "C" fn steps() -> f64 { unsafe { STEPS as f64 } }
