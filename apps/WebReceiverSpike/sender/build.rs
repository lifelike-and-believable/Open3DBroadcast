// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// Links the moq-ffi cdylib (libmoq_ffi.so) built with `--features with_moq_draft18`,
// the same C API the Unreal plugin loads. MOQ_FFI_LIB_DIR overrides the default
// checkout location next to this repository.
fn main() {
    println!("cargo:rerun-if-env-changed=MOQ_FFI_LIB_DIR");
    let dir = std::env::var("MOQ_FFI_LIB_DIR").unwrap_or_else(|_| {
        let manifest = std::env::var("CARGO_MANIFEST_DIR").unwrap();
        format!("{manifest}/../../../../moq-ffi/moq_ffi/target/release")
    });
    println!("cargo:rustc-link-search=native={dir}");
    println!("cargo:rustc-link-lib=dylib=moq_ffi");
    println!("cargo:rustc-link-arg=-Wl,-rpath,{dir}");
}
