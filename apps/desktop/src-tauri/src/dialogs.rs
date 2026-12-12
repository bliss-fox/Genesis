//! Native Windows Explorer Open / Save File Dialogs via Win32 `Comdlg32` (`GetOpenFileNameW` / `GetSaveFileNameW`).
//! Zero external crate overhead; replaces browser `window.prompt()` for STEP/USD/glTF/Bill I/O.

use serde::Deserialize;

#[derive(Debug, Clone, Deserialize)]
pub struct FileFilterSpec {
    pub name: String,
    pub extensions: Vec<String>,
}

#[cfg(windows)]
fn encode_wide_nul(s: &str) -> Vec<u16> {
    use std::ffi::OsStr;
    use std::os::windows::ffi::OsStrExt;
    OsStr::new(s).encode_wide().chain(std::iter::once(0)).collect()
}

#[cfg(windows)]
fn build_filter_buf(filters: &[FileFilterSpec]) -> Vec<u16> {
    use std::ffi::OsStr;
    use std::os::windows::ffi::OsStrExt;

    let mut out: Vec<u16> = Vec::new();
    for f in filters {
        let pattern = f
            .extensions
            .iter()
            .map(|ext| format!("*.{}", ext.trim_start_matches('.')))
            .collect::<Vec<_>>()
            .join(";");
        let label = format!("{} ({})", f.name, pattern);
        out.extend(OsStr::new(&label).encode_wide());
        out.push(0);
        out.extend(OsStr::new(&pattern).encode_wide());
        out.push(0);
    }
    out.extend(OsStr::new("All Files (*.*)").encode_wide());
    out.push(0);
    out.extend(OsStr::new("*.*").encode_wide());
    out.push(0);
    out.push(0); // Double-NUL terminator required by OPENFILENAMEW
    out
}

#[cfg(windows)]
pub fn open_file_dialog(
    title: &str,
    filters: &[FileFilterSpec],
) -> Result<Option<String>, String> {
    use std::mem::{size_of, zeroed};
    use windows_sys::Win32::UI::Controls::Dialogs::{
        GetOpenFileNameW, OFN_EXPLORER, OFN_FILEMUSTEXIST, OFN_NOCHANGEDIR, OFN_PATHMUSTEXIST,
        OPENFILENAMEW,
    };

    let mut file_buf = vec![0u16; 32768];
    let filter_buf = build_filter_buf(filters);
    let title_buf = encode_wide_nul(title);

    unsafe {
        let mut ofn: OPENFILENAMEW = zeroed();
        ofn.lStructSize = size_of::<OPENFILENAMEW>() as u32;
        ofn.lpstrFilter = filter_buf.as_ptr();
        ofn.nFilterIndex = 1;
        ofn.lpstrFile = file_buf.as_mut_ptr();
        ofn.nMaxFile = file_buf.len() as u32;
        ofn.lpstrTitle = title_buf.as_ptr();
        ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

        let ok = GetOpenFileNameW(&mut ofn);
        if ok == 0 {
            return Ok(None);
        }
        let nul_pos = file_buf.iter().position(|&c| c == 0).unwrap_or(file_buf.len());
        let path = String::from_utf16_lossy(&file_buf[..nul_pos]);
        if path.is_empty() {
            Ok(None)
        } else {
            Ok(Some(path))
        }
    }
}

#[cfg(windows)]
pub fn save_file_dialog(
    title: &str,
    default_name: &str,
    default_ext: &str,
    filters: &[FileFilterSpec],
) -> Result<Option<String>, String> {
    use std::ffi::OsStr;
    use std::mem::{size_of, zeroed};
    use std::os::windows::ffi::OsStrExt;
    use windows_sys::Win32::UI::Controls::Dialogs::{
        GetSaveFileNameW, OFN_EXPLORER, OFN_NOCHANGEDIR, OFN_OVERWRITEPROMPT, OFN_PATHMUSTEXIST,
        OPENFILENAMEW,
    };

    let mut file_buf = vec![0u16; 32768];
    let init_wide: Vec<u16> = OsStr::new(default_name).encode_wide().collect();
    let copy_len = init_wide.len().min(file_buf.len() - 1);
    file_buf[..copy_len].copy_from_slice(&init_wide[..copy_len]);

    let filter_buf = build_filter_buf(filters);
    let title_buf = encode_wide_nul(title);
    let ext_buf = encode_wide_nul(default_ext.trim_start_matches('.'));

    unsafe {
        let mut ofn: OPENFILENAMEW = zeroed();
        ofn.lStructSize = size_of::<OPENFILENAMEW>() as u32;
        ofn.lpstrFilter = filter_buf.as_ptr();
        ofn.nFilterIndex = 1;
        ofn.lpstrFile = file_buf.as_mut_ptr();
        ofn.nMaxFile = file_buf.len() as u32;
        ofn.lpstrTitle = title_buf.as_ptr();
        ofn.lpstrDefExt = ext_buf.as_ptr();
        ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;

        let ok = GetSaveFileNameW(&mut ofn);
        if ok == 0 {
            return Ok(None);
        }
        let nul_pos = file_buf.iter().position(|&c| c == 0).unwrap_or(file_buf.len());
        let path = String::from_utf16_lossy(&file_buf[..nul_pos]);
        if path.is_empty() {
            Ok(None)
        } else {
            Ok(Some(path))
        }
    }
}

#[cfg(not(windows))]
pub fn open_file_dialog(
    _title: &str,
    _filters: &[FileFilterSpec],
) -> Result<Option<String>, String> {
    Err("Native file dialog is only implemented on Windows targets".to_string())
}

#[cfg(not(windows))]
pub fn save_file_dialog(
    _title: &str,
    _default_name: &str,
    _default_ext: &str,
    _filters: &[FileFilterSpec],
) -> Result<Option<String>, String> {
    Err("Native file dialog is only implemented on Windows targets".to_string())
}
