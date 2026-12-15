//! ALXR 18.30 groups 1400-byte packets into at most 20 Reed-Solomon shards.
use std::ffi::c_void;

pub const PAYLOAD: usize = 1400;
pub const PERCENT: u16 = 5;

unsafe extern "C" {
    fn reed_solomon_new_static(buf: *mut c_void, len: usize, data: i32, parity: i32)
    -> *mut c_void;
    fn reed_solomon_encode(rs: *mut c_void, shards: *mut *mut u8, count: i32, size: i32) -> i32;
    #[cfg(test)]
    fn reed_solomon_decode(
        rs: *mut c_void,
        shards: *mut *mut u8,
        marks: *mut u8,
        count: i32,
        size: i32,
    ) -> i32;
}

#[derive(Default)]
pub struct Parity {
    // The pinned nanors matrix needs 3 ints plus 2 * data * parity bytes.
    matrix: [u64; 32],
    tail: Vec<u8>,
    pub bytes: Vec<u8>,
    pub first_index: usize,
}

impl Parity {
    pub fn encode(&mut self, frame: &mut [u8]) -> Result<(), String> {
        if frame.is_empty() || frame.len() > 32 * 1024 * 1024 {
            return Err("Invalid ALXR frame size".into());
        }
        let max_data = (18usize * 100).div_ceil(100 + PERCENT as usize);
        let block = frame.len().div_ceil(max_data).div_ceil(PAYLOAD) * PAYLOAD;
        let data = frame.len().div_ceil(block);
        let parity = (data * PERCENT as usize).div_ceil(100);
        self.first_index = data * (block / PAYLOAD);
        self.bytes.resize(parity * block, 0);
        self.tail.resize(block, 0);
        let mut shards = [std::ptr::null_mut(); 20];
        for (idx, chunk) in frame.chunks_mut(block).enumerate() {
            shards[idx] = if chunk.len() == block {
                chunk.as_mut_ptr()
            } else {
                self.tail[..chunk.len()].copy_from_slice(chunk);
                self.tail[chunk.len()..].fill(0);
                self.tail.as_mut_ptr()
            };
        }
        for (idx, chunk) in self.bytes.chunks_mut(block).enumerate() {
            shards[data + idx] = chunk.as_mut_ptr();
        }
        // All pointers stay valid for this synchronous call. No padding bytes go on the wire.
        unsafe {
            let rs = reed_solomon_new_static(
                self.matrix.as_mut_ptr().cast(),
                std::mem::size_of_val(&self.matrix),
                data as i32,
                parity as i32,
            );
            if rs.is_null()
                || reed_solomon_encode(
                    rs,
                    shards.as_mut_ptr(),
                    (data + parity) as i32,
                    block as i32,
                ) != 0
            {
                return Err("ALXR parity encoding failed".into());
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn reconstruct_a_missing_shard_including_padding() {
        let mut fec = Parity::default();
        for len in [27, 1400, 1401, 25200, 25201, 78193, 410000] {
            let mut frame: Vec<_> = (0..len).map(|n| (n * 37 % 251) as u8).collect();
            let original = frame.clone();
            fec.encode(&mut frame).unwrap();
            assert_eq!(frame, original);
            let block = fec.bytes.len(); // 5% of at most 18 data shards rounds up to one.
            let count = fec.first_index * PAYLOAD / block;
            frame.resize(count * block, 0);
            frame[..block].fill(0);
            let mut shards: Vec<_> = frame.chunks_mut(block).map(|s| s.as_mut_ptr()).collect();
            shards.push(fec.bytes.as_mut_ptr());
            let mut marks = vec![0u8; count + 1];
            marks[0] = 1;
            unsafe {
                assert_eq!(
                    reed_solomon_decode(
                        fec.matrix.as_mut_ptr().cast(),
                        shards.as_mut_ptr(),
                        marks.as_mut_ptr(),
                        (count + 1) as i32,
                        block as i32
                    ),
                    0
                );
            }
            assert_eq!(&frame[..len], &original);
        }
    }
}
