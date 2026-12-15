//! Both clients announce on UDP 9943. Probe only compatible announcements or an explicit IP.
use super::*;
use std::{net::UdpSocket, time::Instant};

pub(crate) fn announcement(bytes: &[u8], protocol: &str) -> Option<String> {
    if bytes.len() == sockets20::HANDSHAKE_PACKET_SIZE_BYTES
        && protocol != "alxr"
        && bytes[..4] == *b"ALVR"
        && bytes[4..16].iter().all(|b| *b == 0)
        && u64::from_le_bytes(bytes[16..24].try_into().ok()?) == common20::protocol_id_u64()
    {
        return Some(String::new());
    }
    if protocol == "alvr" {
        return None;
    }
    let (sockets18::HandshakePacket::Client(packet), used) = bin2::serde::decode_from_slice::<
        sockets18::HandshakePacket,
        _,
    >(bytes, sockets18::BINCODE_CONFIG)
    .ok()?
    else {
        return None;
    };
    (used == bytes.len()
        && packet.alvr_name == common18::ALVR_NAME
        && common18::is_version_compatible(&packet.version))
    .then_some(packet.device_name)
}
pub(crate) struct Discovery {
    socket: Option<UdpSocket>,
    candidates: VecDeque<(IpAddr, String, Instant)>,
}
impl Discovery {
    pub(crate) fn new() -> Self {
        Self {
            socket: None,
            candidates: VecDeque::new(),
        }
    }
    pub(crate) fn pause(&mut self) {
        self.socket = None;
        self.candidates.clear();
    }
    pub(crate) fn next(&mut self, config: &Config) -> Result<Option<(IpAddr, String)>, String> {
        if !config.headset_address.is_empty() {
            return Ok(Some((
                config
                    .headset_address
                    .parse()
                    .map_err(|_| "Invalid headset IP")?,
                String::new(),
            )));
        }
        if self.socket.is_none() {
            let socket =
                UdpSocket::bind(("0.0.0.0", 9943)).map_err(|e| format!("Discovery: {e}"))?;
            socket.set_nonblocking(true).map_err(|e| e.to_string())?;
            self.socket = Some(socket);
        }
        let socket = self.socket.as_ref().unwrap();
        let mut buffer = [0u8; 4001];
        for _ in 0..32 {
            match socket.recv_from(&mut buffer) {
                Ok((length, peer)) if length <= 4000 => {
                    if let Some(model) = announcement(&buffer[..length], &config.protocol) {
                        self.candidates.retain(|entry| entry.0 != peer.ip());
                        self.candidates
                            .push_back((peer.ip(), model, Instant::now()));
                        while self.candidates.len() > 16 {
                            self.candidates.pop_front();
                        }
                    }
                }
                Ok(_) => {}
                Err(error) if error.kind() == std::io::ErrorKind::WouldBlock => break,
                Err(error) => return Err(error.to_string()),
            }
        }
        self.candidates
            .retain(|entry| entry.2.elapsed() < Duration::from_secs(10));
        if let Some(entry) = self.candidates.pop_front() {
            let result = (entry.0, entry.1.clone());
            self.candidates.push_back(entry);
            Ok(Some(result))
        } else {
            Ok(None)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn only_compatible_announcements_are_candidates() {
        let mut v20 = [0u8; 56];
        v20[..4].copy_from_slice(b"ALVR");
        v20[16..24].copy_from_slice(&common20::protocol_id_u64().to_le_bytes());
        assert!(announcement(&v20, "auto").is_some());
        assert!(announcement(&v20, "alxr").is_none());
        v20[16] ^= 1;
        assert!(announcement(&v20, "auto").is_none());
        let packet = sockets18::HandshakePacket::Client(sockets18::ClientHandshakePacket {
            alvr_name: common18::ALVR_NAME.into(),
            version: common18::ALVR_VERSION.clone(),
            device_name: "Meta Quest 3".into(),
            hostname: "test.alxr".into(),
            reserved1: String::new(),
            reserved2: String::new(),
        });
        let mut bytes = bin2::serde::encode_to_vec(packet, sockets18::BINCODE_CONFIG).unwrap();
        assert_eq!(announcement(&bytes, "auto"), Some("Meta Quest 3".into()));
        assert!(announcement(&bytes, "alvr").is_none());
        bytes.push(0);
        assert!(announcement(&bytes, "auto").is_none());
        for size in 0..56 {
            assert!(announcement(&v20[..size], "auto").is_none());
        }
    }
}
