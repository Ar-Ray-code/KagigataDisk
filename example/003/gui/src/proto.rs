//! Wire protocol of the touch firmware (see example/003/kagigatadisk_touch/src/proto.h;
//! keep the two in step). 64-byte HID reports, little-endian.

pub const PROTO_VERSION: u8 = 1;
pub const CHANNELS: usize = 4;
pub const REPORT_SIZE: usize = 64;

pub const CMD_INFO: u8 = 0x01;
pub const CMD_GET_CONFIG: u8 = 0x02;
pub const CMD_SET_CONFIG: u8 = 0x03;
pub const CMD_SAVE: u8 = 0x04;
pub const CMD_DEFAULTS: u8 = 0x05;
pub const CMD_RECALIBRATE: u8 = 0x06;
pub const CMD_STREAM: u8 = 0x07;
pub const CMD_GET_STATS: u8 = 0x08;
pub const CMD_CLEAR_STATS: u8 = 0x09;
pub const CMD_BOOTSEL: u8 = 0x7F;

const IN_REPLY: u8 = 0x01;
const IN_STREAM: u8 = 0x02;
const IN_EVENT: u8 = 0x03;

pub const USB_VID: u16 = 0xCAFE;
pub const USB_PID: u16 = 0x4005;

fn u16le(b: &[u8], i: usize) -> u16 {
    u16::from_le_bytes([b[i], b[i + 1]])
}
fn u32le(b: &[u8], i: usize) -> u32 {
    u32::from_le_bytes([b[i], b[i + 1], b[i + 2], b[i + 3]])
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ChannelConfig {
    pub enabled: bool,
    /// Touch when delta > base * on_pct / 100 ...
    pub on_pct: u8,
    /// ... or this many counts, whichever is more.
    pub min_delta: u16,
    /// Release when delta < threshold * release_pct / 100.
    pub release_pct: u8,
    pub on_samples: u8,
    pub off_samples: u8,
    pub drift_shift: u8,
    pub max_hold_ms: u16,
    /// Touched this long = long press (0 = off).
    pub long_press_ms: u16,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Config {
    pub period_ms: u8,
    pub reps: u8,
    pub ch: [ChannelConfig; CHANNELS],
}

impl Default for ChannelConfig {
    fn default() -> Self {
        ChannelConfig {
            enabled: true,
            on_pct: 5,
            min_delta: 8,
            release_pct: 60,
            on_samples: 3,
            off_samples: 3,
            drift_shift: 6,
            max_hold_ms: 0,
            long_press_ms: 0,
        }
    }
}

impl Default for Config {
    fn default() -> Self {
        Config { period_ms: 5, reps: 32, ch: [ChannelConfig::default(); CHANNELS] }
    }
}

impl Config {
    pub const WIRE_LEN: usize = 52;

    pub fn encode(&self) -> [u8; Self::WIRE_LEN] {
        let mut b = [0u8; Self::WIRE_LEN];
        b[0] = self.period_ms;
        b[1] = self.reps;
        for (i, c) in self.ch.iter().enumerate() {
            let o = 4 + 12 * i;
            b[o] = c.enabled as u8;
            b[o + 1] = c.on_pct;
            b[o + 2..o + 4].copy_from_slice(&c.min_delta.to_le_bytes());
            b[o + 4] = c.release_pct;
            b[o + 5] = c.on_samples;
            b[o + 6] = c.off_samples;
            b[o + 7] = c.drift_shift;
            b[o + 8..o + 10].copy_from_slice(&c.max_hold_ms.to_le_bytes());
            b[o + 10..o + 12].copy_from_slice(&c.long_press_ms.to_le_bytes());
        }
        b
    }

    pub fn decode(b: &[u8]) -> Option<Config> {
        if b.len() < Self::WIRE_LEN {
            return None;
        }
        let mut cfg = Config { period_ms: b[0], reps: b[1], ch: [ChannelConfig::default(); CHANNELS] };
        for i in 0..CHANNELS {
            let o = 4 + 12 * i;
            cfg.ch[i] = ChannelConfig {
                enabled: b[o] != 0,
                on_pct: b[o + 1],
                min_delta: u16le(b, o + 2),
                release_pct: b[o + 4],
                on_samples: b[o + 5],
                off_samples: b[o + 6],
                drift_shift: b[o + 7],
                max_hold_ms: u16le(b, o + 8),
                long_press_ms: u16le(b, o + 10),
            };
        }
        Some(cfg)
    }
}

#[derive(Clone, Debug)]
#[allow(dead_code)] // fields kept to mirror the wire format
pub struct Info {
    pub proto: u8,
    pub channels: u8,
    pub gpios: [u8; CHANNELS],
    pub uptime_ms: u32,
    pub fw: String,
}

#[derive(Clone, Copy, Debug, Default)]
pub struct Stats {
    pub count: u32,
    pub last_ms: u32,
    pub max_ms: u32,
    pub total_ms: u32,
    pub long_count: u32,
    pub last_peak: u16,
}

#[derive(Clone, Copy, Debug)]
#[allow(dead_code)]
pub struct Frame {
    pub t_ms: u32,
    pub touched: u8,
    pub over: u8,
    /// Channels held past their long-press time.
    pub long: u8,
    pub raw: [u16; CHANNELS],
    pub base: [u16; CHANNELS],
    pub thr: [u16; CHANNELS],
}

#[derive(Clone, Copy, Debug)]
#[derive(PartialEq, Eq)]
pub enum EventKind {
    Up,
    Down,
    Long,
}

#[derive(Clone, Copy, Debug)]
pub struct Event {
    pub ch: u8,
    pub kind: EventKind,
    pub t_ms: u32,
    pub dur_ms: u32,
    pub peak: u16,
    pub count: u32,
}

#[derive(Clone, Debug)]
pub enum Message {
    Frame(Frame),
    Event(Event),
    Info(Info),
    Config(Config),
    Stats(u8, Stats),
    /// Reply to a command with nothing else to carry (status 0 = ok).
    Ack(u8, u8),
    Disconnected(String),
}

pub fn command(cmd: u8, args: &[u8]) -> [u8; REPORT_SIZE] {
    let mut b = [0u8; REPORT_SIZE];
    b[0] = cmd;
    b[2..2 + args.len()].copy_from_slice(args);
    b
}

pub fn parse(b: &[u8]) -> Option<Message> {
    if b.len() < REPORT_SIZE {
        return None;
    }
    match b[0] {
        IN_STREAM => {
            let mut f = Frame {
                t_ms: u32le(b, 4),
                touched: b[2],
                over: b[3] & 0x0F,
                long: b[3] >> 4,
                raw: [0; CHANNELS],
                base: [0; CHANNELS],
                thr: [0; CHANNELS],
            };
            for i in 0..CHANNELS {
                f.raw[i] = u16le(b, 8 + 6 * i);
                f.base[i] = u16le(b, 10 + 6 * i);
                f.thr[i] = u16le(b, 12 + 6 * i);
            }
            Some(Message::Frame(f))
        }
        IN_EVENT => Some(Message::Event(Event {
            ch: b[1],
            kind: match b[2] {
                0 => EventKind::Up,
                1 => EventKind::Down,
                _ => EventKind::Long,
            },
            t_ms: u32le(b, 4),
            dur_ms: u32le(b, 8),
            peak: u16le(b, 12),
            count: u32le(b, 14),
        })),
        IN_REPLY => {
            let (cmd, status, p) = (b[1], b[2], &b[3..]);
            if status != 0 {
                return Some(Message::Ack(cmd, status));
            }
            match cmd {
                CMD_INFO => {
                    let end = p[10..30].iter().position(|&c| c == 0).unwrap_or(20);
                    Some(Message::Info(Info {
                        proto: p[0],
                        channels: p[1],
                        gpios: [p[2], p[3], p[4], p[5]],
                        uptime_ms: u32le(p, 6),
                        fw: String::from_utf8_lossy(&p[10..10 + end]).into_owned(),
                    }))
                }
                CMD_GET_CONFIG | CMD_SET_CONFIG | CMD_DEFAULTS => {
                    Config::decode(p).map(Message::Config)
                }
                CMD_GET_STATS => Some(Message::Stats(
                    p[0],
                    Stats {
                        count: u32le(p, 1),
                        last_ms: u32le(p, 5),
                        max_ms: u32le(p, 9),
                        total_ms: u32le(p, 13),
                        last_peak: u16le(p, 17),
                        long_count: u32le(p, 19),
                    },
                )),
                _ => Some(Message::Ack(cmd, 0)),
            }
        }
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn config_round_trip() {
        let mut c = Config::default();
        c.period_ms = 7;
        c.ch[2].min_delta = 1234;
        c.ch[3].max_hold_ms = 5000;
        c.ch[1].enabled = false;
        c.ch[0].long_press_ms = 800;
        assert_eq!(Config::decode(&c.encode()), Some(c));
    }

    #[test]
    fn stream_frame() {
        let mut b = [0u8; REPORT_SIZE];
        b[0] = IN_STREAM;
        b[2] = 0b0101;
        b[4..8].copy_from_slice(&1000u32.to_le_bytes());
        b[8 + 6..8 + 8].copy_from_slice(&321u16.to_le_bytes()); // ch1 raw
        match parse(&b) {
            Some(Message::Frame(f)) => {
                assert_eq!(f.touched, 5);
                assert_eq!(f.t_ms, 1000);
                assert_eq!(f.raw[1], 321);
            }
            other => panic!("{other:?}"),
        }
    }
}
