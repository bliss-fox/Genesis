//! Native Windows Shared Memory (mmap) Seqlock-protected reader with persistent handle/view caching.
//!
//! Avoids per-frame `OpenFileMappingW` / `MapViewOfFile` kernel syscalls on 60–120 FPS pose streams:
//! each generation tag is mapped ONCE and cached until a newer generation (`_g2`, `_g3`, ...)
//! replaces it, automatically closing stale section handles on rotation.

const ASMK_MAGIC: &[u8; 4] = b"ASMK";
const ASMK_HEADER_SIZE: usize = 32;
const ASMK_SEQ_OFFSET: usize = 28;
const MAX_SHM_PACKET_BYTES: usize = 128 * 1024 * 1024; // 128 MB hard safety ceiling
const MAX_SEQLOCK_RETRIES: usize = 8;

#[cfg(windows)]
mod win_impl {
    use super::*;
    use std::collections::HashMap;
    use std::ffi::OsStr;
    use std::mem::{size_of, zeroed};
    use std::os::windows::ffi::OsStrExt;
    use std::sync::atomic::{fence, Ordering};
    use std::sync::{Arc, Mutex, OnceLock};
    use std::thread;
    use std::time::Duration;
    use windows_sys::Win32::Foundation::{CloseHandle, HANDLE};
    use windows_sys::Win32::System::Memory::{
        MapViewOfFile, OpenFileMappingW, UnmapViewOfFile, VirtualQuery, FILE_MAP_READ,
        MEMORY_BASIC_INFORMATION, MEMORY_MAPPED_VIEW_ADDRESS,
    };

    struct CachedShmView {
        handle: HANDLE,
        view: MEMORY_MAPPED_VIEW_ADDRESS,
        region_size: usize,
    }

    // Windows HANDLE + read-only mapped view pointers are safe to share across threads;
    // Drop runs only when the final Arc reference exits scope.
    unsafe impl Send for CachedShmView {}
    unsafe impl Sync for CachedShmView {}

    impl Drop for CachedShmView {
        fn drop(&mut self) {
            unsafe {
                if !self.view.Value.is_null() {
                    UnmapViewOfFile(self.view);
                }
                if !self.handle.is_null() {
                    CloseHandle(self.handle);
                }
            }
        }
    }

    impl CachedShmView {
        fn open(tag_name: &str) -> Result<Self, String> {
            let wide: Vec<u16> = OsStr::new(tag_name)
                .encode_wide()
                .chain(std::iter::once(0))
                .collect();
            unsafe {
                let handle = OpenFileMappingW(FILE_MAP_READ, 0, wide.as_ptr());
                if handle.is_null() {
                    return Err(format!("OpenFileMappingW failed for tag '{}'", tag_name));
                }
                // dwNumberOfBytesToMap = 0 maps the full section cleanly across generations.
                let view = MapViewOfFile(handle, FILE_MAP_READ, 0, 0, 0);
                if view.Value.is_null() {
                    CloseHandle(handle);
                    return Err(format!("MapViewOfFile failed for tag '{}'", tag_name));
                }
                let mut mbi: MEMORY_BASIC_INFORMATION = zeroed();
                let queried = VirtualQuery(
                    view.Value,
                    &mut mbi as *mut _,
                    size_of::<MEMORY_BASIC_INFORMATION>(),
                );
                let region_size = if queried != 0 { mbi.RegionSize } else { 0 };
                if region_size < ASMK_HEADER_SIZE {
                    UnmapViewOfFile(view);
                    CloseHandle(handle);
                    return Err(format!(
                        "Mapped SHM region for '{}' smaller than ASMK header ({} bytes)",
                        tag_name, region_size
                    ));
                }
                Ok(Self {
                    handle,
                    view,
                    region_size,
                })
            }
        }
    }

    fn shm_cache() -> &'static Mutex<HashMap<String, Arc<CachedShmView>>> {
        static CACHE: OnceLock<Mutex<HashMap<String, Arc<CachedShmView>>>> = OnceLock::new();
        CACHE.get_or_init(|| Mutex::new(HashMap::new()))
    }

    fn base_channel_key(tag_name: &str) -> &str {
        if let Some((prefix, suffix)) = tag_name.rsplit_once("_g") {
            if !suffix.is_empty() && suffix.chars().all(|c| c.is_ascii_digit()) {
                return prefix;
            }
        }
        tag_name
    }

    #[inline]
    unsafe fn read_u32_le_volatile(base: *const u8, offset: usize) -> u32 {
        let mut b = [0u8; 4];
        for i in 0..4 {
            b[i] = std::ptr::read_volatile(base.add(offset + i));
        }
        u32::from_le_bytes(b)
    }

    pub fn clear_cache() {
        if let Ok(mut guard) = shm_cache().lock() {
            guard.clear();
        }
    }

    fn evict_if_same(tag_name: &str, mapped: &Arc<CachedShmView>) {
        if let Ok(mut cache) = shm_cache().lock() {
            if cache.get(tag_name).is_some_and(|cur| Arc::ptr_eq(cur, mapped)) {
                cache.remove(tag_name);
            }
        }
    }

    pub fn read_named_shm_packet(tag_name: &str) -> Result<Vec<u8>, String> {
        // Hold global cache lock only for lookup/open; release before Seqlock spin/sleep
        // so mesh and pose channels never block each other during writer contention.
        let mapped = {
            let mut cache = shm_cache().lock().unwrap_or_else(|e| e.into_inner());
            if let Some(existing) = cache.get(tag_name) {
                Arc::clone(existing)
            } else {
                // Evict any older generation view belonging to the same channel base so handles never leak!
                let base = base_channel_key(tag_name).to_string();
                cache.retain(|k, _| base_channel_key(k) != base);
                let opened = Arc::new(CachedShmView::open(tag_name)?);
                cache.insert(tag_name.to_string(), Arc::clone(&opened));
                opened
            }
        };

        unsafe {
            let base_ptr = mapped.view.Value as *const u8;
            let cap = mapped.region_size;

            for attempt in 0..MAX_SEQLOCK_RETRIES {
                let seq_before = read_u32_le_volatile(base_ptr, ASMK_SEQ_OFFSET);
                fence(Ordering::Acquire);

                if (seq_before & 1) != 0 {
                    if attempt + 1 < MAX_SEQLOCK_RETRIES {
                        thread::sleep(Duration::from_millis(1));
                        continue;
                    }
                    return Err("Shared memory writer stayed busy (odd commit_seq)".to_string());
                }

                let magic_ok = [
                    std::ptr::read_volatile(base_ptr),
                    std::ptr::read_volatile(base_ptr.add(1)),
                    std::ptr::read_volatile(base_ptr.add(2)),
                    std::ptr::read_volatile(base_ptr.add(3)),
                ] == *ASMK_MAGIC;
                let total_bytes = read_u32_le_volatile(base_ptr, 20) as usize;
                fence(Ordering::Acquire);
                let seq_hdr_after = read_u32_le_volatile(base_ptr, ASMK_SEQ_OFFSET);

                if seq_hdr_after != seq_before {
                    if attempt + 1 < MAX_SEQLOCK_RETRIES {
                        thread::sleep(Duration::from_millis(1));
                        continue;
                    }
                    return Err("Shared memory header changed concurrently during read".to_string());
                }
                if !magic_ok {
                    // Evict stale mapping in case sidecar restarted under same tag name
                    evict_if_same(tag_name, &mapped);
                    return Err("Invalid ASMK magic in shared memory header".to_string());
                }
                if !(ASMK_HEADER_SIZE..=MAX_SHM_PACKET_BYTES).contains(&total_bytes)
                    || total_bytes > cap
                {
                    // Re-open on next call in case section rotated or restarted
                    evict_if_same(tag_name, &mapped);
                    return Err(format!(
                        "ASMK total_bytes={} outside mapped region [{}..{}]",
                        total_bytes, ASMK_HEADER_SIZE, cap
                    ));
                }

                let payload = std::slice::from_raw_parts(base_ptr, total_bytes).to_vec();
                fence(Ordering::Acquire);
                let seq_after = read_u32_le_volatile(base_ptr, ASMK_SEQ_OFFSET);

                let payload_seq = u32::from_le_bytes([
                    payload[ASMK_SEQ_OFFSET],
                    payload[ASMK_SEQ_OFFSET + 1],
                    payload[ASMK_SEQ_OFFSET + 2],
                    payload[ASMK_SEQ_OFFSET + 3],
                ]);

                if seq_after == seq_before && payload_seq == seq_before && (seq_after & 1) == 0 {
                    return Ok(payload);
                }

                if attempt + 1 < MAX_SEQLOCK_RETRIES {
                    thread::sleep(Duration::from_millis(1));
                }
            }
        }
        Err("Exceeded Seqlock retry budget while reading shared memory".to_string())
    }
}

#[cfg(windows)]
pub fn read_named_shm_packet(tag_name: &str) -> Result<Vec<u8>, String> {
    win_impl::read_named_shm_packet(tag_name)
}

#[cfg(windows)]
pub fn clear_shm_cache() {
    win_impl::clear_cache();
}

#[cfg(not(windows))]
pub fn read_named_shm_packet(_tag_name: &str) -> Result<Vec<u8>, String> {
    Err("Windows Shared Memory reader is only active on Windows targets".to_string())
}

#[cfg(not(windows))]
pub fn clear_shm_cache() {}
