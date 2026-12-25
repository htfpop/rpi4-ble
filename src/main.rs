//! Waits on a local socket for a message and runs the matching command from a config file.
//! Only the actions in `Action` exist. A message can pick a configured command, nothing else.

mod speed;
mod wifi;

use std::fs;
use std::io::{BufRead, BufReader, Read, Write};
use std::os::unix::fs::PermissionsExt;
use std::os::unix::net::{UnixListener, UnixStream};
use std::path::Path;
use std::process::Command;
use std::time::{Duration, Instant};

const DEFAULT_SOCKET: &str = "/run/mcu-cmd/sock";
const MAX_MESSAGE: u64 = 512;
const ACT_LED: &str = "/sys/class/leds/ACT"; // the onboard green LED

#[derive(Debug, Clone, PartialEq)]
enum Action {
    Temp,
    Uptime,
    Reboot,
    Shutdown,
    Status,
    Ip,
    Wifi,
    WifiJoin,
    WifiPass,
    CoinToss,
    Speedtest,
    SpeedResult,
    Blink,
    GpioHigh(u8),
    GpioLow(u8),
    GpioRead(u8),
    Say(String),
}

fn parse_action(text: &str) -> Result<Action, String> {
    let (verb, rest) = text.split_once(' ').unwrap_or((text, ""));
    let rest = rest.trim();
    let pin = || match rest.parse::<u8>() {
        Ok(p) if (2..=27).contains(&p) => Ok(p),
        _ => Err(format!("'{verb}' needs a GPIO number from 2 to 27")),
    };
    match verb {
        "temp" if rest.is_empty() => Ok(Action::Temp),
        "uptime" if rest.is_empty() => Ok(Action::Uptime),
        "reboot" if rest.is_empty() => Ok(Action::Reboot),
        "shutdown" if rest.is_empty() => Ok(Action::Shutdown),
        "status" if rest.is_empty() => Ok(Action::Status),
        "ip" if rest.is_empty() => Ok(Action::Ip),
        "wifi" if rest.is_empty() => Ok(Action::Wifi),
        "wifi_join" if rest.is_empty() => Ok(Action::WifiJoin),
        "wifi_pass" if rest.is_empty() => Ok(Action::WifiPass),
        "coin_toss" if rest.is_empty() => Ok(Action::CoinToss),
        "speedtest" if rest.is_empty() => Ok(Action::Speedtest),
        "speed_result" if rest.is_empty() => Ok(Action::SpeedResult),
        "blink" if rest.is_empty() => Ok(Action::Blink),
        "gpio_high" => pin().map(Action::GpioHigh),
        "gpio_low" => pin().map(Action::GpioLow),
        "gpio_read" => pin().map(Action::GpioRead),
        "say" if !rest.is_empty() => Ok(Action::Say(rest.to_string())),
        _ => Err(format!("unknown action '{text}'")),
    }
}

/// Lines are `message = action`. Blank lines and lines starting with # are skipped.
fn parse_config(text: &str) -> Result<Vec<(String, Action)>, String> {
    let mut commands = Vec::new();
    for (number, line) in text.lines().enumerate() {
        let line = line.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let at = |e: String| format!("config line {}: {e}", number + 1);
        let (name, action) = line
            .split_once('=')
            .ok_or_else(|| at("expected 'message = action'".into()))?;
        let name = normalize(name);
        if name.is_empty() || name == "help" {
            return Err(at("the message is empty or reserved".into()));
        }
        commands.push((name, parse_action(action.trim()).map_err(at)?));
    }
    Ok(commands)
}

/// Phones capitalise and add spaces, so compare case-insensitively with single spaces.
fn normalize(message: &str) -> String {
    message.split_whitespace().collect::<Vec<_>>().join(" ").to_lowercase()
}

/// Flashes a sysfs LED five times (1.5 s, inside the Bluetooth service's 3 s wait), then
/// leaves it solid on. Writing 0 drops the LED's trigger, so it is set again at the end.
fn blink_led(led: &Path) -> Result<(), String> {
    let write = |file: &str, value: &str| {
        fs::write(led.join(file), value).map_err(|e| format!("cannot set the LED: {e}"))
    };
    for _ in 0..5 {
        write("brightness", "0")?;
        std::thread::sleep(Duration::from_millis(150));
        write("brightness", "255")?;
        std::thread::sleep(Duration::from_millis(150));
    }
    write("trigger", "default-on")
}

fn output(program: &str, args: &[&str]) -> Result<String, String> {
    let out = Command::new(program).args(args).output().map_err(|e| e.to_string())?;
    if out.status.success() {
        Ok(String::from_utf8_lossy(&out.stdout).trim().to_string())
    } else {
        Err(String::from_utf8_lossy(&out.stderr).trim().to_string())
    }
}

fn pinctrl(args: &[&str]) -> Result<String, String> {
    output("pinctrl", args)
}

/// `verb` is a systemctl power verb. Delayed so the reply reaches the phone first.
fn power(verb: &str, reply: &str) -> Result<String, String> {
    // Unit tests must never restart or switch off the machine they run on.
    if cfg!(test) {
        return Ok(format!("test build, {verb} not run"));
    }
    output("sudo", &["-n", "systemd-run", "--quiet", "--on-active=5", "systemctl", verb])?;
    Ok(reply.to_string())
}

fn available_mb(meminfo: &str) -> Option<u64> {
    let line = meminfo.lines().find(|l| l.starts_with("MemAvailable:"))?;
    let kb: u64 = line.split_whitespace().nth(1)?.parse().ok()?;
    Some(kb / 1024)
}

/// Picks the network name and signal out of `iw dev wlan0 link`.
fn format_wifi(link: &str) -> String {
    let field = |key: &str| link.lines().find_map(|l| l.trim().strip_prefix(key)).map(str::trim);
    match field("SSID:") {
        Some(name) => format!("{name}, signal {}", field("signal:").unwrap_or("unknown")),
        None => "not connected".to_string(),
    }
}

/// The kernel reports thousandths of a degree Celsius; reply in Fahrenheit.
fn format_temp(milli_celsius: f32) -> String {
    format!("CPU {:.1} F", milli_celsius / 1000.0 * 9.0 / 5.0 + 32.0)
}

fn coin_side(random: u8) -> &'static str {
    if random & 1 == 0 {
        "heads"
    } else {
        "tails"
    }
}

fn run(action: &Action) -> Result<String, String> {
    match action {
        Action::Reboot => power("reboot", "rebooting in 5 s"),
        Action::Shutdown => power("poweroff", "shutting down in 5 s; unplug and replug to start again"),
        Action::Status => {
            let temp = run(&Action::Temp)?;
            let up = run(&Action::Uptime)?;
            let load = fs::read_to_string("/proc/loadavg").map_err(|e| e.to_string())?;
            let mem = fs::read_to_string("/proc/meminfo").map_err(|e| e.to_string())?;
            Ok(format!(
                "{temp}, {up}, load {}, {} MB free",
                load.split_whitespace().next().unwrap_or("?"),
                available_mb(&mem).ok_or("bad meminfo")?
            ))
        }
        Action::Ip => {
            let all = output("hostname", &["-I"])?;
            Ok(all.split_whitespace().next().unwrap_or("no network address").to_string())
        }
        Action::Wifi => {
            let link = format_wifi(&output("iw", &["dev", "wlan0", "link"])?);
            Ok(match wifi::last_result() {
                Some(last) => format!("{link}; last change: {last}"),
                None => link,
            })
        }
        // These two need the rest of the message, so `respond` handles them.
        Action::WifiJoin | Action::WifiPass => Err("send it with a value".to_string()),
        Action::CoinToss => {
            // One random byte from the kernel; its lowest bit is an even split.
            let mut byte = [0u8; 1];
            fs::File::open("/dev/urandom")
                .and_then(|mut f| f.read_exact(&mut byte))
                .map_err(|e| e.to_string())?;
            Ok(coin_side(byte[0]).to_string())
        }
        Action::Speedtest => speed::start(),
        Action::SpeedResult => Ok(speed::result()),
        Action::Blink => {
            blink_led(Path::new(ACT_LED))?;
            Ok("blinked the green LED 5 times".to_string())
        }
        Action::Temp => {
            let raw = fs::read_to_string("/sys/class/thermal/thermal_zone0/temp")
                .map_err(|e| e.to_string())?;
            let milli: f32 = raw.trim().parse().map_err(|_| "bad temperature".to_string())?;
            Ok(format_temp(milli))
        }
        Action::Uptime => {
            let raw = fs::read_to_string("/proc/uptime").map_err(|e| e.to_string())?;
            let secs: f64 = raw
                .split_whitespace()
                .next()
                .and_then(|s| s.parse().ok())
                .ok_or("bad uptime")?;
            let mins = secs as u64 / 60;
            Ok(format!("up {}h {}m", mins / 60, mins % 60))
        }
        Action::GpioHigh(p) => pinctrl(&["set", &p.to_string(), "op", "dh"]).map(|_| format!("GPIO{p} high")),
        Action::GpioLow(p) => pinctrl(&["set", &p.to_string(), "op", "dl"]).map(|_| format!("GPIO{p} low")),
        Action::GpioRead(p) => pinctrl(&["get", &p.to_string()]),
        Action::Say(text) => Ok(text.clone()),
    }
}

fn find<'a>(commands: &'a [(String, Action)], message: &str) -> Option<&'a Action> {
    let wanted = normalize(message);
    commands.iter().find(|(name, _)| *name == wanted).map(|(_, action)| action)
}

/// What follows a command name, with its capitals and spaces kept: "Wifi Join My Net" -> "My Net".
fn argument<'a>(message: &'a str, name: &str) -> Option<&'a str> {
    let mut rest = message.trim();
    for word in name.split(' ') {
        let (first, tail) = rest.split_once(char::is_whitespace).unwrap_or((rest, ""));
        if first.to_lowercase() != word {
            return None;
        }
        rest = tail.trim_start();
    }
    Some(rest)
}

/// Keeps Wi-Fi passwords out of the logs.
fn redact(message: &str) -> &str {
    if normalize(message).starts_with("wifi pass") {
        "wifi pass ********"
    } else {
        message.trim()
    }
}

fn respond(commands: &[(String, Action)], pending: &mut wifi::Pending, message: &str) -> String {
    if normalize(message) == "help" {
        let names: Vec<&str> = commands.iter().map(|(n, _)| n.as_str()).collect();
        return format!("commands: {}", names.join(", "));
    }
    for (name, action) in commands {
        let result = match (action, argument(message, name)) {
            (Action::WifiJoin, Some(ssid)) => pending.join(ssid, Instant::now()),
            (Action::WifiPass, Some(password)) => pending
                .password(password, Instant::now())
                .and_then(|ssid| wifi::start(ssid, password.to_string())),
            _ => continue,
        };
        return result.unwrap_or_else(|e| e);
    }
    match find(commands, message) {
        Some(action) => run(action).unwrap_or_else(|e| format!("error: {e}")),
        None => "unknown command, send help".to_string(),
    }
}

/// The config is read for every message, so edits apply without a restart.
fn handle(
    mut stream: UnixStream,
    config_path: &str,
    pending: &mut wifi::Pending,
) -> std::io::Result<()> {
    stream.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut message = String::new();
    BufReader::new((&stream).take(MAX_MESSAGE)).read_line(&mut message)?;
    let reply = match fs::read_to_string(config_path) {
        Ok(text) => match parse_config(&text) {
            Ok(commands) => respond(&commands, pending, &message),
            Err(e) => e,
        },
        Err(e) => format!("cannot read config: {e}"),
    };
    println!("{:?} -> {reply}", redact(&message));
    writeln!(stream, "{reply}")
}

fn main() -> std::io::Result<()> {
    let args: Vec<String> = std::env::args().collect();
    let home = std::env::var("HOME").unwrap_or_default();
    let config = args
        .get(1)
        .cloned()
        .unwrap_or_else(|| format!("{home}/.config/mcu-cmd/commands.conf"));
    let socket = args.get(2).map(String::as_str).unwrap_or(DEFAULT_SOCKET);

    let _ = fs::remove_file(socket);
    let listener = UnixListener::bind(socket)?;
    fs::set_permissions(socket, fs::Permissions::from_mode(0o600))?;
    println!("waiting on {socket}, commands from {config}");
    let mut pending = wifi::Pending::default();
    for stream in listener.incoming() {
        if let Err(e) = stream.and_then(|s| handle(s, &config, &mut pending)) {
            eprintln!("connection failed: {e}");
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_commands_and_skips_comments() {
        let c = parse_config("# hi\n\nLed  On = gpio_high 17\nhi = say hello there\n").unwrap();
        assert_eq!(c[0], ("led on".into(), Action::GpioHigh(17)));
        assert_eq!(c[1], ("hi".into(), Action::Say("hello there".into())));
    }

    #[test]
    fn rejects_bad_pins_and_unknown_actions() {
        assert!(parse_config("a = gpio_high 99").is_err());
        assert!(parse_config("a = gpio_low x").is_err());
        assert!(parse_config("a = shell rm -rf /").is_err());
        assert!(parse_config("help = temp").is_err());
    }

    #[test]
    fn only_configured_messages_match() {
        let c = parse_config("ping = say pong").unwrap();
        assert_eq!(respond(&c, &mut wifi::Pending::default(), "  PING \n"), "pong");
        assert_eq!(respond(&c, &mut wifi::Pending::default(), "ping; reboot"), "unknown command, send help");
        assert_eq!(respond(&c, &mut wifi::Pending::default(), "help"), "commands: ping");
    }

    // Power actions are stubbed in test builds (see `power`), so nothing here can switch the Pi off.

    #[test]
    fn temperature_is_reported_in_fahrenheit() {
        assert_eq!(format_temp(0.0), "CPU 32.0 F");
        assert_eq!(format_temp(56000.0), "CPU 132.8 F");
        assert_eq!(format_temp(100000.0), "CPU 212.0 F");
    }

    #[test]
    fn parses_the_newer_actions() {
        for (text, action) in [
            ("status", Action::Status),
            ("ip", Action::Ip),
            ("wifi", Action::Wifi),
            ("shutdown", Action::Shutdown),
            ("blink", Action::Blink),
        ] {
            assert_eq!(parse_action(text), Ok(action));
        }
        assert!(parse_action("shutdown now").is_err());
        assert!(parse_action("blink 17").is_err());
    }

    #[test]
    fn reads_free_memory_and_wifi() {
        assert_eq!(available_mb("MemTotal: 9 kB\nMemAvailable:    2048 kB\n"), Some(2));
        assert_eq!(available_mb("nothing"), None);
        let link = "Connected to aa:bb\n\tSSID: home net\n\tsignal: -52 dBm\n";
        assert_eq!(format_wifi(link), "home net, signal -52 dBm");
        assert_eq!(format_wifi("Not connected."), "not connected");
    }

    #[test]
    fn blink_leaves_the_led_solid_on() {
        // A temporary folder stands in for /sys, so the real LED is not touched.
        let led = std::env::temp_dir().join(format!("mcu-cmd-led-{}", std::process::id()));
        fs::create_dir_all(&led).unwrap();
        blink_led(&led).unwrap();
        assert_eq!(fs::read_to_string(led.join("brightness")).unwrap(), "255");
        assert_eq!(fs::read_to_string(led.join("trigger")).unwrap(), "default-on");
        fs::remove_dir_all(led).unwrap();
    }

    #[test]
    fn shipped_config_folds_temp_and_uptime_into_status() {
        let commands = parse_config(include_str!("../commands.conf")).unwrap();
        let names: Vec<&str> = commands.iter().map(|(n, _)| n.as_str()).collect();
        assert!(names.contains(&"status"));
        assert!(!names.contains(&"temp") && !names.contains(&"uptime"));
    }

    #[test]
    fn reboot_and_shutdown_need_no_secret() {
        // `power` is stubbed in test builds, so neither one really runs.
        let config = "reboot = reboot\nshutdown = shutdown";
        assert_eq!(ask(config, "reboot"), "test build, reboot not run");
        assert_eq!(ask(config, "Shutdown"), "test build, poweroff not run");
    }

    #[test]
    fn wifi_takes_two_messages_and_keeps_capitals() {
        let c = parse_config("wifi = wifi\nwifi join = wifi_join\nwifi pass = wifi_pass").unwrap();
        let mut pending = wifi::Pending::default();
        let first = respond(&c, &mut pending, "Wifi Join My Cafe");
        assert!(first.ends_with("(for My Cafe)"), "{first}");
        // Test builds never touch the network (see `wifi::start`).
        let second = respond(&c, &mut pending, "Wifi pass SecretPass1");
        assert_eq!(second, "test build, not joining My Cafe");
        assert_eq!(argument("wifi pass  Ab Cd ", "wifi pass"), Some("Ab Cd"));
    }

    #[test]
    fn passwords_are_not_logged() {
        assert_eq!(redact("WiFi  Pass hunter2hunter2"), "wifi pass ********");
        assert_eq!(redact("wifi password abc"), "wifi pass ********");
        assert_eq!(redact(" status "), "status");
    }

    #[test]
    fn speed_test_commands_answer_without_using_the_network() {
        let c = parse_config("speedtest = speedtest\nspeedresult = speed_result").unwrap();
        let mut pending = wifi::Pending::default();
        assert_eq!(respond(&c, &mut pending, "Speedtest"), "test build, no speed test run");
        assert_eq!(respond(&c, &mut pending, "speedresult"), "no result yet, send speedtest");
    }

    #[test]
    fn coin_toss_is_an_even_split() {
        let heads = (0..=255u8).filter(|b| coin_side(*b) == "heads").count();
        assert_eq!(heads, 128);
        let c = parse_config("cointoss = coin_toss").unwrap();
        let reply = respond(&c, &mut wifi::Pending::default(), "CoinToss");
        assert!(reply == "heads" || reply == "tails", "{reply}");
    }

    #[test]
    fn config_errors_name_the_line() {
        let e = parse_config("ping = say pong\n\nbroken line").unwrap_err();
        assert!(e.starts_with("config line 3:"), "{e}");
    }

    #[test]
    fn pin_range_is_enforced_at_both_ends() {
        assert!(parse_action("gpio_high 1").is_err());
        assert!(parse_action("gpio_high 28").is_err());
        assert_eq!(parse_action("gpio_read 2"), Ok(Action::GpioRead(2)));
        assert_eq!(parse_action("gpio_low 27"), Ok(Action::GpioLow(27)));
    }

    #[test]
    fn actions_reject_extra_words() {
        assert!(parse_action("reboot now").is_err());
        assert!(parse_action("temp please").is_err());
        assert!(parse_action("say").is_err());
        assert_eq!(parse_action("reboot"), Ok(Action::Reboot));
    }

    fn ask(config: &str, message: &str) -> String {
        let path = std::env::temp_dir().join(format!(
            "mcu-cmd-test-{}-{:?}",
            std::process::id(),
            std::thread::current().id()
        ));
        fs::write(&path, config).unwrap();
        let (mut phone, daemon) = UnixStream::pair().unwrap();
        writeln!(phone, "{message}").unwrap();
        handle(daemon, path.to_str().unwrap(), &mut wifi::Pending::default()).unwrap();
        let mut reply = String::new();
        phone.read_to_string(&mut reply).unwrap();
        fs::remove_file(path).unwrap();
        reply.trim().to_string()
    }

    #[test]
    fn answers_over_the_socket() {
        assert_eq!(ask("ping = say pong", "Ping"), "pong");
        assert_eq!(ask("ping = say pong", "nope"), "unknown command, send help");
        assert!(ask("ping = dance", "ping").starts_with("config line 1:"));
    }

}
