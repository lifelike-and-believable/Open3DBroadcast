// Copyright 2026 Lifelike & Believable. All Rights Reserved.

//! Hand-written declarations of the moq_ffi.h C API (draft 18 build), the subset the plugin uses.
#![allow(dead_code)]
use std::ffi::{c_char, c_void, CStr};

pub const MOQ_OK: i32 = 0;
pub const MOQ_STATE_DISCONNECTED: i32 = 0;
pub const MOQ_STATE_CONNECTING: i32 = 1;
pub const MOQ_STATE_CONNECTED: i32 = 2;
pub const MOQ_STATE_FAILED: i32 = 3;
pub const MOQ_DELIVERY_DATAGRAM: i32 = 0;
pub const MOQ_DELIVERY_STREAM: i32 = 1;

#[repr(C)]
pub struct MoqResult {
    pub code: i32,
    pub message: *const c_char,
}
pub enum MoqClient {}
pub enum MoqPublisher {}
pub enum MoqSubscriber {}

pub type ConnCb = extern "C" fn(*mut c_void, i32);
pub type DataCb = extern "C" fn(*mut c_void, *const u8, usize);

extern "C" {
    pub fn moq_init() -> bool;
    pub fn moq_version() -> *const c_char;
    pub fn moq_client_create() -> *mut MoqClient;
    pub fn moq_client_destroy(c: *mut MoqClient);
    pub fn moq_connect(c: *mut MoqClient, url: *const c_char, cb: ConnCb, user: *mut c_void) -> MoqResult;
    pub fn moq_disconnect(c: *mut MoqClient) -> MoqResult;
    pub fn moq_announce_namespace(c: *mut MoqClient, ns: *const c_char) -> MoqResult;
    pub fn moq_create_publisher_ex(c: *mut MoqClient, ns: *const c_char, track: *const c_char, mode: i32) -> *mut MoqPublisher;
    pub fn moq_publisher_destroy(p: *mut MoqPublisher);
    pub fn moq_publish_data(p: *mut MoqPublisher, data: *const u8, len: usize, mode: i32) -> MoqResult;
    pub fn moq_subscribe(c: *mut MoqClient, ns: *const c_char, track: *const c_char, cb: DataCb, user: *mut c_void) -> *mut MoqSubscriber;
    pub fn moq_subscriber_destroy(s: *mut MoqSubscriber);
    pub fn moq_is_subscribed(s: *const MoqSubscriber) -> bool;
    pub fn moq_free_str(s: *const c_char);
    pub fn moq_last_error() -> *const c_char;
}

pub fn last_error() -> String {
    unsafe {
        let p = moq_last_error();
        if p.is_null() { String::new() } else { CStr::from_ptr(p).to_string_lossy().into_owned() }
    }
}

/// Code and message of a MoqResult; frees the message.
pub fn take(r: MoqResult) -> (i32, String) {
    let msg = if r.message.is_null() {
        String::new()
    } else {
        let s = unsafe { CStr::from_ptr(r.message) }.to_string_lossy().into_owned();
        unsafe { moq_free_str(r.message) };
        s
    };
    (r.code, msg)
}

pub fn state_name(s: i32) -> &'static str {
    match s {
        MOQ_STATE_DISCONNECTED => "DISCONNECTED",
        MOQ_STATE_CONNECTING => "CONNECTING",
        MOQ_STATE_CONNECTED => "CONNECTED",
        MOQ_STATE_FAILED => "FAILED",
        _ => "?",
    }
}

/// scheme://host:port only: never the path, which carries the relay token.
pub fn display_addr(url: &str) -> String {
    let (scheme, rest) = url.split_once("://").unwrap_or(("https", url));
    let host = rest.split(|c| c == '/' || c == '?' || c == '#').next().unwrap_or("");
    let host = host.rsplit('@').next().unwrap_or(host);
    format!("{scheme}://{host}")
}

/// Relay URL with the token (env O3DB_MOQ_RELAY_TOKEN) appended as the path, like the plugin's BuildConnectUrl.
pub fn connect_url(relay: &str) -> (String, bool) {
    let base = relay.trim().trim_end_matches('/');
    match std::env::var("O3DB_MOQ_RELAY_TOKEN").ok().map(|t| t.trim().to_string()).filter(|t| !t.is_empty()) {
        Some(t) => (format!("{base}/{t}"), true),
        None => (base.to_string(), false),
    }
}

/// Library text with the token replaced, for printing.
pub fn redact(text: &str) -> String {
    match std::env::var("O3DB_MOQ_RELAY_TOKEN") {
        Ok(t) if !t.trim().is_empty() => text.replace(t.trim(), "<token>"),
        _ => text.to_string(),
    }
}

pub extern "C" fn on_state(_user: *mut c_void, state: i32) {
    let msg = if state == MOQ_STATE_FAILED || state == MOQ_STATE_DISCONNECTED { redact(&last_error()) } else { String::new() };
    eprintln!("[state] {}{}", state_name(state), if msg.is_empty() { String::new() } else { format!(" ({msg})") });
}
