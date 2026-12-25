//! Changing Wi-Fi in two messages: `wifi join NAME`, then `wifi pass PASSWORD`.
//! If the new network cannot be joined, the Pi goes back to the one it was on.

use std::io::Write;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Mutex;
use std::time::{Duration, Instant};

/// How long `wifi join` waits for its password.
const PASSWORD_WINDOW: Duration = Duration::from_secs(120);

static BUSY: AtomicBool = AtomicBool::new(false);
static LAST: Mutex<String> = Mutex::new(String::new());

/// The network named by `wifi join`, until the password arrives.
#[derive(Default)]
pub struct Pending(Option<(String, Instant)>);

impl Pending {
    pub fn join(&mut self, ssid: &str, now: Instant) -> Result<String, String> {
        // A leading dash would be read by nmcli as an option.
        if ssid.is_empty() || ssid.len() > 32 || ssid.starts_with('-') {
            return Err("send: wifi join NETWORKNAME (up to 32 characters)".into());
        }
        self.0 = Some((ssid.to_string(), now));
        Ok(format!("now send within 2 min: wifi pass PASSWORD (for {ssid})"))
    }

    /// Returns the network to join once a usable password has arrived.
    pub fn password(&mut self, password: &str, now: Instant) -> Result<String, String> {
        match &self.0 {
            Some((_, asked)) if now.duration_since(*asked) <= PASSWORD_WINDOW => {}
            _ => {
                self.0 = None;
                return Err("first send: wifi join NETWORKNAME".into());
            }
        }
        if !(8..=63).contains(&password.len()) {
            return Err("a Wi-Fi password is 8 to 63 characters, send wifi pass again".into());
        }
        Ok(self.0.take().map(|(ssid, _)| ssid).unwrap_or_default())
    }
}

/// Runs the change with `nmcli` and describes what happened.
pub fn switch(
    nmcli: &mut dyn FnMut(&[&str]) -> Result<String, String>,
    ssid: &str,
    password: &str,
    stamp: u64,
) -> String {
    let previous = nmcli(&["-t", "-f", "NAME,DEVICE", "connection", "show", "--active"])
        .ok()
        .and_then(|list| list.lines().find_map(|l| l.strip_suffix(":wlan0").map(str::to_string)));
    let profile = format!("mcu-wifi-{stamp}");
    let _ = nmcli(&["device", "wifi", "rescan"]);
    let joined = nmcli(&[
        "--wait", "30", "device", "wifi", "connect", ssid, "password", password, "ifname",
        "wlan0", "name", &profile,
    ]);
    if joined.is_ok() {
        // Prefer the new network after a reboot; the old one stays saved as a fallback.
        let _ = nmcli(&["connection", "modify", &profile, "connection.autoconnect-priority", "10"]);
        return format!("joined {ssid}");
    }
    let _ = nmcli(&["connection", "delete", "id", &profile]);
    match previous {
        Some(name) if nmcli(&["connection", "up", "id", &name]).is_ok() => {
            format!("could not join {ssid}, back on the previous network")
        }
        _ => format!("could not join {ssid}"),
    }
}

/// Splits a `connect` call into the helper's arguments and the password, which must not
/// appear on a `sudo` command line because sudo writes those to the journal.
fn hide_password<'a>(args: &[&'a str]) -> Option<([&'a str; 2], &'a str)> {
    let after = |key: &str| args.iter().position(|a| *a == key).and_then(|i| args.get(i + 1));
    Some(([after("connect")?, after("name")?], after("password")?))
}

fn run_nmcli(args: &[&str]) -> Result<String, String> {
    let Some(([ssid, profile], password)) = hide_password(args) else {
        let mut all = vec!["-n", "nmcli"];
        all.extend_from_slice(args);
        return crate::output("sudo", &all);
    };
    let mut child = Command::new("sudo")
        .args(["-n", "/usr/local/sbin/mcu-wifi-connect", ssid, profile])
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|e| e.to_string())?;
    if let Some(mut stdin) = child.stdin.take() {
        writeln!(stdin, "{password}").map_err(|e| e.to_string())?;
    }
    match child.wait() {
        Ok(status) if status.success() => Ok(String::new()),
        _ => Err("connect failed".into()),
    }
}

/// Starts the change in the background, because it takes longer than the phone waits.
pub fn start(ssid: String, password: String) -> Result<String, String> {
    if cfg!(test) {
        return Ok(format!("test build, not joining {ssid}"));
    }
    if BUSY.swap(true, Ordering::SeqCst) {
        return Err("a Wi-Fi change is already running".into());
    }
    let reply = format!("joining {ssid}, send wifi in 40 s to check");
    std::thread::spawn(move || {
        std::thread::sleep(Duration::from_secs(1));
        let stamp = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_or(0, |d| d.as_secs());
        let mut nmcli = |args: &[&str]| run_nmcli(args);
        let result = switch(&mut nmcli, &ssid, &password, stamp);
        println!("wifi change: {result}");
        if let Ok(mut last) = LAST.lock() {
            *last = result;
        }
        BUSY.store(false, Ordering::SeqCst);
    });
    Ok(reply)
}

/// The outcome of the latest change, for the `wifi` command.
pub fn last_result() -> Option<String> {
    LAST.lock().ok().filter(|s| !s.is_empty()).map(|s| s.clone())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A stand-in for nmcli that records calls and can refuse to connect.
    fn run_switch(connect_works: bool) -> (String, Vec<String>) {
        let mut calls = Vec::new();
        let result = switch(
            &mut |args| {
                calls.push(args.join(" "));
                if args.contains(&"--active") {
                    Ok("lo:lo\nhome:wlan0".into())
                } else if args.contains(&"connect") && !connect_works {
                    Err("Secrets were required".into())
                } else {
                    Ok(String::new())
                }
            },
            "Cafe Net",
            "password123",
            7,
        );
        (result, calls)
    }

    #[test]
    fn success_keeps_the_new_network_first() {
        let (result, calls) = run_switch(true);
        assert_eq!(result, "joined Cafe Net");
        assert!(calls.iter().any(|c| c.contains("modify mcu-wifi-7") && c.ends_with(" 10")));
        assert!(!calls.iter().any(|c| c.contains("delete")));
    }

    #[test]
    fn failure_goes_back_to_the_previous_network() {
        let (result, calls) = run_switch(false);
        assert_eq!(result, "could not join Cafe Net, back on the previous network");
        assert!(calls.contains(&"connection delete id mcu-wifi-7".to_string()));
        assert_eq!(calls.last().unwrap(), "connection up id home");
    }

    #[test]
    fn password_needs_a_recent_join() {
        let start = Instant::now();
        let mut pending = Pending::default();
        assert!(pending.password("password123", start).is_err());
        pending.join("home", start).unwrap();
        assert!(pending.password("short", start).is_err());
        assert_eq!(pending.password("password123", start), Ok("home".into()));
        assert!(pending.password("password123", start).is_err());
        pending.join("home", start).unwrap();
        assert!(pending.password("password123", start + Duration::from_secs(121)).is_err());
    }

    #[test]
    fn password_is_kept_off_the_command_line() {
        let args = ["--wait", "30", "device", "wifi", "connect", "Cafe", "password", "s3cretpass",
            "ifname", "wlan0", "name", "mcu-wifi-1"];
        assert_eq!(hide_password(&args), Some((["Cafe", "mcu-wifi-1"], "s3cretpass")));
        assert_eq!(hide_password(&["connection", "up", "id", "home"]), None);
    }

    #[test]
    fn network_name_is_checked() {
        let mut pending = Pending::default();
        let now = Instant::now();
        assert!(pending.join("", now).is_err());
        assert!(pending.join("--help", now).is_err());
        assert!(pending.join(&"x".repeat(33), now).is_err());
    }
}
