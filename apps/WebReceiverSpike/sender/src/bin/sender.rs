// Copyright 2026 Lifelike & Believable. All Rights Reserved.

//! Publishes a .o3dscap capture, looping, on a MoQ relay the way the plugin's MoQ sender does:
//! moq_connect -> moq_announce_namespace("mocap/<session>") -> moq_create_publisher_ex(ns, track, mode)
//! -> moq_publish_data(.., mode) (Open3DTransportMoQ: MoQSessionWrapper.cpp, MoQSender.cpp).
#[path = "../ffi.rs"]
mod ffi;
use ffi::*;
use std::ffi::{c_void, CString};
use std::io::Read;
use std::time::{Duration, Instant};

struct Args { relay: String, session: String, capture: String, fps: Option<f64>, seconds: Option<f64>, track: String, datagram: bool }

fn parse() -> Args {
    let mut a = Args { relay: String::new(), session: "spike".into(), capture: String::new(), fps: None, seconds: None, track: "primary".into(), datagram: false };
    let mut it = std::env::args().skip(1);
    while let Some(k) = it.next() {
        let mut v = || it.next().unwrap_or_else(|| { eprintln!("missing value for {k}"); std::process::exit(2) });
        match k.as_str() {
            "--relay" => a.relay = v(),
            "--session" => a.session = v(),
            "--capture" => a.capture = v(),
            "--fps" => a.fps = Some(v().parse().expect("--fps number")),
            "--seconds" => a.seconds = Some(v().parse().expect("--seconds number")),
            "--track" => a.track = v(),
            "--datagram" => a.datagram = true,
            _ => { eprintln!("usage: o3db-moq-sender --relay URL --session NAME --capture FILE [--fps N] [--seconds N] [--track primary] [--datagram]\ntoken: env O3DB_MOQ_RELAY_TOKEN"); std::process::exit(2) }
        }
    }
    if a.relay.is_empty() || a.capture.is_empty() { eprintln!("--relay and --capture are required"); std::process::exit(2) }
    a
}

/// Records of a .o3dscap v1 file: (recv_wallclock_us, wire bytes). Format: src/o3ds/capture.cpp.
fn read_capture(path: &str) -> Vec<(u64, Vec<u8>)> {
    let mut b = Vec::new();
    std::fs::File::open(path).expect("open capture").read_to_end(&mut b).unwrap();
    assert!(b.len() >= 34 && &b[..8] == b"O3DSCAP\0", "not a .o3dscap file");
    assert_eq!(u16::from_le_bytes([b[8], b[9]]), 1, "unsupported capture version");
    let mut pos = u16::from_le_bytes([b[10], b[11]]) as usize;
    let mut out = Vec::new();
    while pos + 12 <= b.len() {
        let t = u64::from_le_bytes(b[pos..pos + 8].try_into().unwrap());
        let n = u32::from_le_bytes(b[pos + 8..pos + 12].try_into().unwrap()) as usize;
        pos += 12;
        if pos + n > b.len() { break; } // truncated tail is the end, as in ReadCaptureRecord
        out.push((t, b[pos..pos + n].to_vec()));
        pos += n;
    }
    out
}

fn main() {
    let a = parse();
    let recs = read_capture(&a.capture);
    assert!(!recs.is_empty(), "capture has no records");
    let total_us = recs.last().unwrap().0 - recs[0].0;
    let mean_dt = if recs.len() > 1 { total_us as f64 / (recs.len() - 1) as f64 / 1e6 } else { 1.0 / 60.0 };
    eprintln!("capture: {} records, {} bytes total, mean interval {:.2} ms", recs.len(), recs.iter().map(|r| r.1.len()).sum::<usize>(), mean_dt * 1e3);

    let mode = if a.datagram { MOQ_DELIVERY_DATAGRAM } else { MOQ_DELIVERY_STREAM };
    let ns = format!("mocap/{}", a.session);
    let (url, has_token) = connect_url(&a.relay);
    eprintln!("relay {} ({}), namespace {}, track {}, mode {}", display_addr(&url), if has_token { "token set" } else { "no token" }, ns, a.track, if a.datagram { "datagram" } else { "stream" });

    unsafe {
        moq_init();
        let client = moq_client_create();
        let curl = CString::new(url).unwrap();
        let (code, msg) = take(moq_connect(client, curl.as_ptr(), on_state, std::ptr::null_mut::<c_void>()));
        if code != MOQ_OK { eprintln!("moq_connect failed ({code}): {} / {}", redact(&msg), redact(&last_error())); std::process::exit(1) }
        let cns = CString::new(ns.clone()).unwrap();
        let ctrack = CString::new(a.track.clone()).unwrap();
        let (code, msg) = take(moq_announce_namespace(client, cns.as_ptr()));
        if code != MOQ_OK { eprintln!("moq_announce_namespace failed ({code}): {msg}"); std::process::exit(1) }
        let publisher = moq_create_publisher_ex(client, cns.as_ptr(), ctrack.as_ptr(), mode);
        if publisher.is_null() { eprintln!("moq_create_publisher_ex failed: {}", redact(&last_error())); std::process::exit(1) }
        eprintln!("publishing {ns}/{}", a.track);

        let start = Instant::now();
        let mut sent = 0u64; let mut bytes = 0u64; let mut refused = 0u64;
        let mut next = Instant::now();
        'outer: loop {
            let mut prev_t = recs[0].0;
            for (t, data) in &recs {
                let dt = match a.fps { Some(f) => 1.0 / f, None => if *t > prev_t { (*t - prev_t) as f64 / 1e6 } else { mean_dt } };
                prev_t = *t;
                next += Duration::from_secs_f64(dt);
                if let Some(w) = next.checked_duration_since(Instant::now()) { std::thread::sleep(w); }
                if a.seconds.map_or(false, |s| start.elapsed().as_secs_f64() >= s) { break 'outer; }
                let (code, msg) = take(moq_publish_data(publisher, data.as_ptr(), data.len(), mode));
                if code == MOQ_OK { sent += 1; bytes += data.len() as u64; } else {
                    refused += 1;
                    if refused <= 3 || refused % 100 == 0 { eprintln!("moq_publish_data failed ({code}): {}", redact(&msg)); }
                    if code == 2 /* CONNECTION_FAILED */ || code == 3 /* NOT_CONNECTED */ { break 'outer; }
                }
                if sent % 300 == 0 && sent > 0 { eprintln!("sent {sent} objects, {bytes} bytes"); }
            }
        }
        eprintln!("done: sent {sent} objects, {bytes} bytes, {refused} refused");
        moq_publisher_destroy(publisher);
        moq_disconnect(client);
        moq_client_destroy(client);
    }
}
