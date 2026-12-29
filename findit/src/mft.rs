use crate::indexer::{ExcludeRules, IndexOptions};
use crate::model::{
    FileEntry, FileIndex, IndexMethod, IndexProgress, IndexStats, ROOT_PARENT,
};
use std::collections::HashMap;
use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Instant;

/// Reasons why direct NTFS MFT enumeration could not be used for a root.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MftError {
    /// Root is not a bare Windows drive root like `C:\\`.
    NotDriveRoot,
    /// Volume filesystem is not NTFS.
    NotNtfs,
    /// Opening `\\.\X:` returned `ERROR_ACCESS_DENIED` (requires Administrator privileges).
    AccessDenied,
    /// Win32 API error code or non-Windows platform.
    Unsupported(u32),
    /// Cancelled while enumerating.
    Cancelled,
}

/// Extract a drive letter if `path` is a bare Windows drive root (e.g. `C:\\` or `C:`).
pub fn drive_letter_from_root(path: &Path) -> Option<char> {
    let s = path.to_string_lossy();
    let b = s.as_bytes();
    if b.len() == 2 && b[0].is_ascii_alphabetic() && b[1] == b':' {
        return Some((b[0] as char).to_ascii_uppercase());
    }
    if b.len() == 3 && b[0].is_ascii_alphabetic() && b[1] == b':' && (b[2] == b'\\' || b[2] == b'/')
    {
        return Some((b[0] as char).to_ascii_uppercase());
    }
    None
}

#[cfg(not(windows))]
pub fn try_index_ntfs_volume(
    _root: &Path,
    _options: &IndexOptions,
    _rules: &ExcludeRules,
    _progress_cb: Option<&(dyn Fn(IndexProgress) + Send + Sync)>,
    _cancel: &AtomicBool,
) -> Result<FileIndex, MftError> {
    Err(MftError::Unsupported(0))
}

#[cfg(windows)]
pub fn try_index_ntfs_volume(
    root: &Path,
    options: &IndexOptions,
    rules: &ExcludeRules,
    progress_cb: Option<&(dyn Fn(IndexProgress) + Send + Sync)>,
    cancel: &AtomicBool,
) -> Result<FileIndex, MftError> {
    use std::ffi::c_void;
    use std::mem::size_of;
    use std::ptr::{null, null_mut};

    const GENERIC_READ: u32 = 0x8000_0000;
    const FILE_SHARE_READ: u32 = 0x0000_0001;
    const FILE_SHARE_WRITE: u32 = 0x0000_0002;
    const FILE_SHARE_DELETE: u32 = 0x0000_0004;
    const OPEN_EXISTING: u32 = 3;
    const INVALID_HANDLE_VALUE: *mut c_void = (-1isize) as *mut c_void;
    const ERROR_ACCESS_DENIED: u32 = 5;
    const ERROR_HANDLE_EOF: u32 = 38;
    const FILE_ATTRIBUTE_DIRECTORY: u32 = 0x0010;
    const FILE_ATTRIBUTE_REPARSE_POINT: u32 = 0x0400;
    const FSCTL_ENUM_USN_DATA: u32 = 0x0009_00b3;
    const FSCTL_QUERY_USN_JOURNAL: u32 = 0x0009_00f4;
    const FRN_MASK: u64 = 0x0000_FFFF_FFFF_FFFF;
    const NTFS_ROOT_FRN: u64 = 5;

    #[repr(C)]
    struct MftEnumDataV0 {
        start_file_reference_number: u64,
        low_usn: i64,
        high_usn: i64,
    }

    #[repr(C)]
    #[derive(Default)]
    struct UsnJournalDataV0 {
        usn_journal_id: u64,
        first_usn: i64,
        next_usn: i64,
        lowest_valid_usn: i64,
        max_usn: i64,
        maximum_size: u64,
        allocation_delta: u64,
    }

    extern "system" {
        fn GetVolumeInformationW(
            lpRootPathName: *const u16,
            lpVolumeNameBuffer: *mut u16,
            nVolumeNameSize: u32,
            lpVolumeSerialNumber: *mut u32,
            lpMaximumComponentLength: *mut u32,
            lpFileSystemFlags: *mut u32,
            lpFileSystemNameBuffer: *mut u16,
            nFileSystemNameSize: u32,
        ) -> i32;
        fn CreateFileW(
            lpFileName: *const u16,
            dwDesiredAccess: u32,
            dwShareMode: u32,
            lpSecurityAttributes: *const c_void,
            dwCreationDisposition: u32,
            dwFlagsAndAttributes: u32,
            hTemplateFile: *mut c_void,
        ) -> *mut c_void;
        fn DeviceIoControl(
            hDevice: *mut c_void,
            dwIoControlCode: u32,
            lpInBuffer: *const c_void,
            nInBufferSize: u32,
            lpOutBuffer: *mut c_void,
            nOutBufferSize: u32,
            lpBytesReturned: *mut u32,
            lpOverlapped: *mut c_void,
        ) -> i32;
        fn CloseHandle(hObject: *mut c_void) -> i32;
        fn GetLastError() -> u32;
    }

    struct HandleGuard(*mut c_void);
    impl Drop for HandleGuard {
        fn drop(&mut self) {
            if self.0 != INVALID_HANDLE_VALUE && !self.0.is_null() {
                unsafe {
                    CloseHandle(self.0);
                }
            }
        }
    }

    let start = Instant::now();
    let letter = drive_letter_from_root(root).ok_or(MftError::NotDriveRoot)?;
    let root_str = format!("{}:\\", letter);
    let root_wide: Vec<u16> = root_str.encode_utf16().chain(std::iter::once(0)).collect();

    // Verify filesystem is NTFS.
    let mut fs_name = [0u16; 32];
    let ok_vol = unsafe {
        GetVolumeInformationW(
            root_wide.as_ptr(),
            null_mut(),
            0,
            null_mut(),
            null_mut(),
            null_mut(),
            fs_name.as_mut_ptr(),
            fs_name.len() as u32,
        )
    };
    if ok_vol == 0 {
        return Err(MftError::Unsupported(unsafe { GetLastError() }));
    }
    let fs_len = fs_name.iter().position(|&c| c == 0).unwrap_or(fs_name.len());
    let fs_str = String::from_utf16_lossy(&fs_name[..fs_len]);
    if !fs_str.eq_ignore_ascii_case("NTFS") {
        return Err(MftError::NotNtfs);
    }

    // Open raw volume handle \.X:
    let dev_path = format!("\\\\.\\{}:", letter);
    let dev_wide: Vec<u16> = dev_path.encode_utf16().chain(std::iter::once(0)).collect();
    let raw_handle = unsafe {
        CreateFileW(
            dev_wide.as_ptr(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            null(),
            OPEN_EXISTING,
            0,
            null_mut(),
        )
    };
    if raw_handle == INVALID_HANDLE_VALUE || raw_handle.is_null() {
        let err = unsafe { GetLastError() };
        if err == ERROR_ACCESS_DENIED {
            return Err(MftError::AccessDenied);
        }
        return Err(MftError::Unsupported(err));
    }
    let _guard = HandleGuard(raw_handle);

    // Query USN journal for high_usn; fall back to i64::MAX if journal is inactive.
    let mut jdata = UsnJournalDataV0::default();
    let mut jbytes: u32 = 0;
    let j_ok = unsafe {
        DeviceIoControl(
            raw_handle,
            FSCTL_QUERY_USN_JOURNAL,
            null(),
            0,
            (&mut jdata as *mut UsnJournalDataV0).cast::<c_void>(),
            size_of::<UsnJournalDataV0>() as u32,
            &mut jbytes,
            null_mut(),
        )
    };
    let high_usn = if j_ok != 0 { jdata.next_usn } else { i64::MAX };

    let mut med = MftEnumDataV0 {
        start_file_reference_number: 0,
        low_usn: 0,
        high_usn,
    };

    let mut buf = vec![0u8; 1024 * 1024]; // 1 MB ioctl buffer
    let mut raw_dirs: HashMap<u64, (u64, String)> = HashMap::with_capacity(65_536);
    let mut raw_files: Vec<(u64, String)> = Vec::with_capacity(262_144);
    let mut skipped_reparse = 0usize;
    let mut next_report = options.progress_interval;

    loop {
        if cancel.load(Ordering::Relaxed) {
            return Err(MftError::Cancelled);
        }
        let mut bytes_returned: u32 = 0;
        let ok = unsafe {
            DeviceIoControl(
                raw_handle,
                FSCTL_ENUM_USN_DATA,
                (&med as *const MftEnumDataV0).cast::<c_void>(),
                size_of::<MftEnumDataV0>() as u32,
                buf.as_mut_ptr().cast::<c_void>(),
                buf.len() as u32,
                &mut bytes_returned,
                null_mut(),
            )
        };
        if ok == 0 {
            let err = unsafe { GetLastError() };
            if err == ERROR_HANDLE_EOF {
                break;
            }
            if err == ERROR_ACCESS_DENIED {
                return Err(MftError::AccessDenied);
            }
            return Err(MftError::Unsupported(err));
        }

        let got = bytes_returned as usize;
        if got < 8 {
            break;
        }
        med.start_file_reference_number = u64::from_le_bytes(buf[0..8].try_into().unwrap());

        let mut offset = 8usize;
        while offset + 60 <= got {
            let rec_len = u32::from_le_bytes(buf[offset..offset + 4].try_into().unwrap()) as usize;
            if rec_len < 60 || offset + rec_len > got {
                break;
            }
            let major_ver = u16::from_le_bytes(buf[offset + 4..offset + 6].try_into().unwrap());
            if major_ver == 2 {
                let frn =
                    u64::from_le_bytes(buf[offset + 8..offset + 16].try_into().unwrap()) & FRN_MASK;
                let parent_frn =
                    u64::from_le_bytes(buf[offset + 16..offset + 24].try_into().unwrap())
                        & FRN_MASK;
                let attrs = u32::from_le_bytes(buf[offset + 52..offset + 56].try_into().unwrap());
                let name_len =
                    u16::from_le_bytes(buf[offset + 56..offset + 58].try_into().unwrap()) as usize;
                let name_off =
                    u16::from_le_bytes(buf[offset + 58..offset + 60].try_into().unwrap()) as usize;

                // Skip NTFS internal metadata records ($MFT, $LogFile, etc.).
                if frn >= 24 && offset + name_off + name_len <= offset + rec_len && name_len >= 2 {
                    if options.skip_reparse_points && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0 {
                        skipped_reparse += 1;
                    } else {
                        let name_bytes = &buf[offset + name_off..offset + name_off + name_len];
                        let u16s: Vec<u16> = name_bytes
                            .as_chunks::<2>().0.iter()
                            .map(|c| u16::from_le_bytes([c[0], c[1]]))
                            .collect();
                        let name = String::from_utf16_lossy(&u16s);
                        if !name.is_empty() {
                            if (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 {
                                raw_dirs.insert(frn, (parent_frn, name));
                            } else {
                                raw_files.push((parent_frn, name));
                            }
                        }
                    }
                }
            }
            offset += rec_len;
        }

        if options.progress_interval > 0 {
            if let Some(cb) = progress_cb {
                let total = raw_files.len() + raw_dirs.len();
                if total >= next_report {
                    cb(IndexProgress {
                        files: raw_files.len(),
                        dirs: raw_dirs.len(),
                        errors: 0,
                    });
                    next_report = total + options.progress_interval;
                }
            }
        }
    }

    // Build interned DirNode table anchored at NTFS_ROOT_FRN (5) -> "X:\".
    let mut index = FileIndex {
        roots: vec![root_str.clone()],
        ..Default::default()
    };
    let root_id = index.push_dir(ROOT_PARENT, root_str);

    // State per FRN: None = unvisited, Some(Some(id)) = accepted, Some(None) = excluded or orphan.
    let mut resolved: HashMap<u64, Option<u32>> = HashMap::with_capacity(raw_dirs.len() + 1);
    resolved.insert(NTFS_ROOT_FRN, Some(root_id));
    let mut excluded_dirs = 0usize;

    fn resolve_dir(
        frn: u64,
        raw_dirs: &HashMap<u64, (u64, String)>,
        resolved: &mut HashMap<u64, Option<u32>>,
        index: &mut FileIndex,
        rules: &ExcludeRules,
        excluded_dirs: &mut usize,
        depth: usize,
    ) -> Option<u32> {
        if let Some(&cached) = resolved.get(&frn) {
            return cached;
        }
        if depth > 128 {
            resolved.insert(frn, None);
            return None;
        }
        let (parent_frn, name) = raw_dirs.get(&frn)?;
        let parent_id = resolve_dir(
            *parent_frn,
            raw_dirs,
            resolved,
            index,
            rules,
            excluded_dirs,
            depth + 1,
        );
        let parent_id = match parent_id {
            Some(pid) => pid,
            None => {
                resolved.insert(frn, None);
                return None;
            }
        };

        if !rules.is_empty() {
            let name_lower = name.to_lowercase();
            let parent_path = index.resolve_dir_path(parent_id);
            let full_path = if parent_path.ends_with('\\') {
                format!("{}{}", parent_path, name)
            } else {
                format!("{}\\{}", parent_path, name)
            };
            if rules.is_excluded(&name_lower, &full_path) {
                *excluded_dirs += 1;
                resolved.insert(frn, None);
                return None;
            }
        }

        let id = index.push_dir(parent_id, name.clone());
        resolved.insert(frn, Some(id));
        Some(id)
    }

    let dir_frns: Vec<u64> = raw_dirs.keys().copied().collect();
    let mut accepted_dirs = 0usize;
    for frn in dir_frns {
        if let Some(id) = resolve_dir(
            frn,
            &raw_dirs,
            &mut resolved,
            &mut index,
            rules,
            &mut excluded_dirs,
            0,
        ) {
            accepted_dirs += 1;
            if options.include_dirs {
                let node = &index.dirs[id as usize];
                index.entries.push(FileEntry::new(
                    node.parent,
                    node.name.to_string(),
                    0,
                    0,
                    0,
                    true,
                    false,
                ));
            }
        }
    }

    let mut accepted_files = 0usize;
    index.entries.reserve(raw_files.len());
    for (parent_frn, name) in raw_files {
        if let Some(Some(parent_id)) = resolved.get(&parent_frn).copied() {
            accepted_files += 1;
            index.entries.push(FileEntry::new(
                parent_id, name, 0, 0, 0, false, false,
            ));
        }
    }

    index.stats = IndexStats {
        files: accepted_files,
        dirs: accepted_dirs,
        errors: 0,
        skipped_reparse,
        excluded_dirs,
        duration: start.elapsed(),
        cancelled: false,
        method: IndexMethod::Mft,
    };

    Ok(index)
}
