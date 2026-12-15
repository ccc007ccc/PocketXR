fn main() {
    let source = "../../.cache/deps/alxr18/alvr/server/cpp/ALVR-common/nanors";
    println!("cargo:rerun-if-changed={source}");
    cc::Build::new()
        .file(format!("{source}/rs.c"))
        .include(format!("{source}/deps/obl"))
        .flag_if_supported("-std=c11")
        .compile("alxr_nanors");
}
