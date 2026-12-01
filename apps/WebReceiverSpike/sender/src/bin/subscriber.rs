// Copyright 2026 Lifelike & Believable. All Rights Reserved.

//! Native subscriber check: subscribes mocap/<session>/<track> and counts objects and bytes.
#[path = "../ffi.rs"]
mod ffi;
use ffi::*;
use std::ffi::{c_void, CString};
use std::sync::atomic::{AtomicU64, Ordering::Relaxed};
use std::time::{Duration, Instant};

static OBJS: AtomicU64 = AtomicU64::new(0);
static BYTES: AtomicU64 = AtomicU64::new(0);
static FIRST_US: AtomicU64 = AtomicU64::new(u64::MAX);
static LAST_IDX: AtomicU64 = AtomicU64::new(0);

extern "C" fn on_data(_u: *mut c_void, data: *const u8, len: usize) {
    OBJS.fetch_add(1, Relaxed);
    BYTES.fetch_add(len as u64, Relaxed);
    if len >= 8 {
        // test captures (make-test-capture) carry the record index in the first 8 bytes
        let idx = u64::from_le_bytes(unsafe { std::slice::from_raw_parts(data, 8) }.try_into().unwrap());
        LAST_IDX.store(idx, Relaxed);
    }
}

fn main() {
    let (mut relay, mut session, mut track, mut seconds) = (String::new(), "spike".to_string(), "primary".to_string(), 10.0f64);
    let mut it = std::env::args().skip(1);
    while let Some(k) = it.next() {
        let v = it.next().unwrap_or_default();
        match k.as_str() { "--relay" => relay = v, "--session" => session = v, "--track" => track = v, "--seconds" => seconds = v.parse().unwrap(), _ => { eprintln!("usage: o3db-moq-subscriber --relay URL --session NAME [--track primary] [--seconds 10]"); std::process::exit(2) } }
    }
    if relay.is_empty() { eprintln!("--relay required"); std::process::exit(2) }
    let (url, has_token) = connect_url(&relay);
    eprintln!("relay {} ({})", display_addr(&url), if has_token { "token set" } else { "no token" });
    unsafe {
        moq_init();
        let client = moq_client_create();
        let curl = CString::new(url).unwrap();
        let (code, msg) = take(moq_connect(client, curl.as_ptr(), on_state, std::ptr::null_mut()));
        if code != MOQ_OK { eprintln!("moq_connect failed ({code}): {} / {}", redact(&msg), redact(&last_error())); std::process::exit(1) }
        let ns = CString::new(format!("mocap/{session}")).unwrap();
        let ctrack = CString::new(track).unwrap();
        let sub = moq_subscribe(client, ns.as_ptr(), ctrack.as_ptr(), on_data, std::ptr::null_mut());
        if sub.is_null() { eprintln!("moq_subscribe failed: {}", redact(&last_error())); std::process::exit(1) }
        let start = Instant::now();
        while start.elapsed().as_secs_f64() < seconds {
            std::thread::sleep(Duration::from_millis(500));
            if OBJS.load(Relaxed) > 0 && FIRST_US.load(Relaxed) == u64::MAX { FIRST_US.store(start.elapsed().as_micros() as u64, Relaxed); }
        }
        let first = FIRST_US.load(Relaxed);
        println!("received {} objects, {} bytes in {:.1}s (subscribed={}, first object after ~{}, last index {})",
            OBJS.load(Relaxed), BYTES.load(Relaxed), seconds, moq_is_subscribed(sub),
            if first == u64::MAX { "never".into() } else { format!("{:.1}s", first as f64 / 1e6) }, LAST_IDX.load(Relaxed));
        moq_subscriber_destroy(sub);
        moq_disconnect(client);
        moq_client_destroy(client);
    }
}
