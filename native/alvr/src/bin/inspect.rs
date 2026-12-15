fn main() {
    println!(
        "ALVR20 {}",
        serde_json::to_string_pretty(&session20::SessionConfig::default()).unwrap()
    );
    println!(
        "ALXR18 {}",
        serde_json::to_string_pretty(&session18::SessionDesc::default()).unwrap()
    );
}
