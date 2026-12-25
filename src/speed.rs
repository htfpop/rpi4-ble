//! Runs the `speedtest` program in the background, because it takes longer than the phone waits.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Mutex;

static BUSY: AtomicBool = AtomicBool::new(false);
static LAST: Mutex<String> = Mutex::new(String::new());

pub fn start() -> Result<String, String> {
    if cfg!(test) {
        return Ok("test build, no speed test run".to_string());
    }
    if BUSY.swap(true, Ordering::SeqCst) {
        return Err("a speed test is already running".into());
    }
    if let Ok(mut last) = LAST.lock() {
        last.clear();
    }
    std::thread::spawn(|| {
        // A failed direction still prints a report, so use whatever was printed.
        let result = std::process::Command::new("/usr/local/bin/speedtest")
            .output()
            .map(|o| String::from_utf8_lossy(&o.stdout).trim().to_string())
            .unwrap_or_else(|e| format!("speed test could not start: {e}"));
        println!("speed test: {result}");
        if let Ok(mut last) = LAST.lock() {
            *last = result;
        }
        BUSY.store(false, Ordering::SeqCst);
    });
    Ok("testing, send speedresult in 30 s".to_string())
}

pub fn result() -> String {
    if BUSY.load(Ordering::SeqCst) {
        return "still testing".to_string();
    }
    match LAST.lock() {
        Ok(last) if !last.is_empty() => last.clone(),
        _ => "no result yet, send speedtest".to_string(),
    }
}
