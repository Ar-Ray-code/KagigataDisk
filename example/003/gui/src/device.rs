//! The hidraw connection (Linux). The firmware's vendor HID interface needs no
//! driver: the device shows up as /dev/hidrawN, found through sysfs by VID:PID.
use std::fs::{self, File, OpenOptions};
use std::io::{Read, Write};
use std::path::PathBuf;
use std::sync::mpsc::Sender;
use std::thread;

use crate::proto::{self, Message, REPORT_SIZE};

/// The hidraw node of the touch firmware, if one is attached.
pub fn find() -> Option<PathBuf> {
    let want = format!("HID_ID=0003:{:08X}:{:08X}", proto::USB_VID, proto::USB_PID);
    let mut nodes: Vec<_> = fs::read_dir("/sys/class/hidraw").ok()?.flatten().collect();
    nodes.sort_by_key(|e| e.file_name());
    for e in nodes {
        let uevent = fs::read_to_string(e.path().join("device/uevent")).unwrap_or_default();
        if uevent.lines().any(|l| l.eq_ignore_ascii_case(&want)) {
            return Some(PathBuf::from("/dev").join(e.file_name()));
        }
    }
    None
}

pub struct Device {
    writer: File,
}

impl Device {
    /// Opens the node and starts the reader thread, which sends everything the
    /// device reports to `tx` (and calls `wake` so the UI redraws).
    pub fn open(
        path: &PathBuf,
        tx: Sender<Message>,
        wake: impl Fn() + Send + 'static,
    ) -> std::io::Result<Device> {
        let writer = OpenOptions::new().read(true).write(true).open(path)?;
        let mut reader = writer.try_clone()?;
        thread::spawn(move || {
            let mut buf = [0u8; REPORT_SIZE];
            loop {
                match reader.read(&mut buf) {
                    Ok(n) if n == REPORT_SIZE => {
                        if let Some(m) = proto::parse(&buf) {
                            if tx.send(m).is_err() {
                                return;
                            }
                            wake();
                        }
                    }
                    Ok(_) => {}
                    Err(e) => {
                        let _ = tx.send(Message::Disconnected(e.to_string()));
                        wake();
                        return;
                    }
                }
            }
        });
        Ok(Device { writer })
    }

    pub fn send(&mut self, cmd: u8, args: &[u8]) -> std::io::Result<()> {
        self.writer.write_all(&proto::command(cmd, args))
    }
}
