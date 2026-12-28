// Copyright 2026 Lifelike & Believable. All Rights Reserved.

//! Writes a synthetic .o3dscap (format: src/o3ds/capture.cpp) of arbitrary payload bytes, for transport testing only.
use std::io::Write;

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let out = a.get(1).expect("usage: make-test-capture OUT.o3dscap [records=300] [fps=60] [bytes=2000]");
    let n: u64 = a.get(2).map(|s| s.parse().unwrap()).unwrap_or(300);
    let fps: u64 = a.get(3).map(|s| s.parse().unwrap()).unwrap_or(60);
    let size: usize = a.get(4).map(|s| s.parse().unwrap()).unwrap_or(2000);
    let mut f = std::io::BufWriter::new(std::fs::File::create(out).unwrap());
    let desc = b"synthetic transport-test capture (not O3DS frames)";
    f.write_all(b"O3DSCAP\0").unwrap();
    f.write_all(&1u16.to_le_bytes()).unwrap();
    f.write_all(&((34 + desc.len()) as u16).to_le_bytes()).unwrap();
    f.write_all(&1u32.to_le_bytes()).unwrap(); // flags: UTC-us
    f.write_all(&0u64.to_le_bytes()).unwrap(); // base wallclock unset
    f.write_all(&0u32.to_le_bytes()).unwrap();
    f.write_all(&0u32.to_le_bytes()).unwrap();
    f.write_all(&(desc.len() as u16).to_le_bytes()).unwrap();
    f.write_all(desc).unwrap();
    let base = 1_700_000_000_000_000u64;
    for i in 0..n {
        f.write_all(&(base + i * 1_000_000 / fps).to_le_bytes()).unwrap();
        f.write_all(&(size as u32).to_le_bytes()).unwrap();
        // first 8 bytes: record index (lets the subscriber check order/loss), rest arbitrary
        let mut p: Vec<u8> = (0..size).map(|j| ((i as usize * 31 + j * 7) & 0xff) as u8).collect();
        p[..8].copy_from_slice(&i.to_le_bytes());
        f.write_all(&p).unwrap();
    }
}
