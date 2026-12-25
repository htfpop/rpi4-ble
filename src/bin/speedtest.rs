//! Internet speed test: ping to 1.1.1.1, then download and upload against speed.cloudflare.com.
//! One run moves about 35 MB.

use std::io::Write;
use std::process::{Command, Stdio};
use std::thread;
use std::time::Instant;

const STREAMS: usize = 4; // one connection alone often cannot fill a fast link
const DOWN_BYTES: usize = 25_000_000;
const UP_BYTES: usize = 10_000_000;
const HOST: &str = "https://speed.cloudflare.com";

fn mbps(bytes: u64, seconds: f64) -> f64 {
    if seconds <= 0.0 {
        0.0
    } else {
        bytes as f64 * 8.0 / seconds / 1_000_000.0
    }
}

/// The average from ping's "rtt min/avg/max/mdev = 9.1/10.2/11.0/0.5 ms" line.
fn parse_ping(output: &str) -> Option<f64> {
    let line = output.lines().find(|l| l.starts_with("rtt ") || l.starts_with("round-trip "))?;
    line.split('=').nth(1)?.trim().split('/').nth(1)?.parse().ok()
}

fn report(ping: Option<f64>, down: Result<f64, String>, up: Result<f64, String>) -> String {
    let ping = ping.map_or("n/a".to_string(), |ms| format!("{ms:.0} ms"));
    let speed = |r: Result<f64, String>| match r {
        Ok(v) => format!("{v:.1} Mbps"),
        Err(e) => format!("failed ({e})"),
    };
    format!("ping {ping}, down {}, up {}", speed(down), speed(up))
}

/// One curl transfer. Returns the number of bytes moved.
fn transfer(upload: bool, bytes: usize) -> Result<u64, String> {
    let mut curl = Command::new("curl");
    curl.args(["-sS", "--fail", "--max-time", "30", "-o", "/dev/null", "-w"]);
    if upload {
        curl.args(["%{size_upload}", "-H", "Content-Type: application/octet-stream"])
            .args(["--data-binary", "@-"])
            .arg(format!("{HOST}/__up"))
            .stdin(Stdio::piped());
    } else {
        curl.arg("%{size_download}")
            .arg(format!("{HOST}/__down?bytes={bytes}"))
            .stdin(Stdio::null());
    }
    let mut child = curl
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| e.to_string())?;
    if let Some(mut stdin) = child.stdin.take() {
        // If curl gives up early the write fails; curl's own error is reported below.
        let _ = stdin.write_all(&vec![0u8; bytes]);
    }
    let out = child.wait_with_output().map_err(|e| e.to_string())?;
    if !out.status.success() {
        return Err(String::from_utf8_lossy(&out.stderr).trim().to_string());
    }
    String::from_utf8_lossy(&out.stdout)
        .trim()
        .parse()
        .map_err(|_| "unexpected curl output".to_string())
}

fn measure(upload: bool, total: usize) -> Result<f64, String> {
    let start = Instant::now();
    let workers: Vec<_> = (0..STREAMS)
        .map(|_| thread::spawn(move || transfer(upload, total / STREAMS)))
        .collect();
    let mut moved = 0;
    for worker in workers {
        moved += worker.join().map_err(|_| "worker crashed".to_string())??;
    }
    Ok(mbps(moved, start.elapsed().as_secs_f64()))
}

fn main() {
    let ping = Command::new("ping")
        .args(["-c", "5", "-q", "1.1.1.1"])
        .output()
        .ok()
        .and_then(|o| parse_ping(&String::from_utf8_lossy(&o.stdout)));
    let down = measure(false, DOWN_BYTES);
    let up = measure(true, UP_BYTES);
    let failed = down.is_err() || up.is_err();
    println!("{}", report(ping, down, up));
    if failed {
        std::process::exit(1);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn converts_bytes_and_seconds_to_megabits() {
        assert_eq!(mbps(12_500_000, 1.0), 100.0);
        assert_eq!(mbps(25_000_000, 4.0), 50.0);
        assert_eq!(mbps(1, 0.0), 0.0);
    }

    #[test]
    fn reads_the_average_ping() {
        let out = "5 packets transmitted, 5 received, 0% packet loss\nrtt min/avg/max/mdev = 9.1/10.2/11.0/0.5 ms\n";
        assert_eq!(parse_ping(out), Some(10.2));
        assert_eq!(parse_ping("5 packets transmitted, 0 received, 100% packet loss"), None);
    }

    #[test]
    fn report_shows_what_failed() {
        assert_eq!(report(Some(9.6), Ok(145.23), Ok(22.0)), "ping 10 ms, down 145.2 Mbps, up 22.0 Mbps");
        assert_eq!(report(None, Err("timeout".into()), Ok(1.0)), "ping n/a, down failed (timeout), up 1.0 Mbps");
    }
}
