//! ps3dk-run: the application's data served from the host (`--app-home <dir>`), read-only, over a file connection
//! the run hook opens to the callback port.  See docs/design/ps3dk-run-app-data.md.
//!
//! The connection's first frame is FS_HELLO {run id} tagged under the run key with direction 'F', sequence 0; the
//! host answers FS_HELLO_OK {run id} with direction 'f', sequence 0.  Every later request carries the next 'F'
//! sequence number and its reply the same number under 'f'.  Requests start with a u32 request id.
use crate::proto::{self, be32, be64, MAGIC, MAX_FRAME, TAG};
use std::collections::HashMap;
use std::fs::{self, File};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::time::{Instant, UNIX_EPOCH};

pub const T_FS_HELLO: u8 = 50; // u32 run id
pub const T_FS_HELLO_OK: u8 = 51; // u32 run id
pub const T_FS_OPEN: u8 = 52; // req, u16 path len, path
pub const T_FS_OPENED: u8 = 53; // req, s32 handle or error, u8 type, u64 size, u64 mtime
pub const T_FS_READ: u8 = 54; // req, u32 handle, u64 offset, u32 length
pub const T_FS_DATA: u8 = 55; // req, s32 bytes or error, data
pub const T_FS_STAT: u8 = 56; // req, u16 path len, path
pub const T_FS_STATR: u8 = 57; // req, s32 0 or error, u8 type, u64 size, u64 mtime
pub const T_FS_LIST: u8 = 58; // req, u16 path len, path
pub const T_FS_LISTR: u8 = 59; // req, s32 0 or error, u8 truncated, u32 n, n x (u8 type, u64 size, u16 len, name)
pub const T_FS_CLOSE: u8 = 60; // req, u32 handle
pub const T_FS_CLOSED: u8 = 61; // req, s32 0 or error

pub const DIR_FS: u8 = b'F'; // hook -> host
pub const DIR_FS_HOST: u8 = b'f'; // host -> hook

/// Errors in replies (negative; the hook maps them to lv2 / cellFs codes).
pub const E_NOENT: i32 = -1;
pub const E_ISDIR: i32 = -2;
pub const E_NOTDIR: i32 = -3;
pub const E_IO: i32 = -4;
pub const E_INVAL: i32 = -5;
pub const E_BADF: i32 = -6;
pub const E_MFILE: i32 = -7;

pub const TYPE_FILE: u8 = b'f';
pub const TYPE_DIR: u8 = b'd';

/// Largest read answered in one reply: the frame limit minus the reply's own fields.
pub const MAX_READ: u32 = MAX_FRAME - 16;
const MAX_HANDLES: usize = 1024;

/// A path relative to the served directory: printable ASCII, '/'-separated, no empty, "." or ".." component, no
/// backslash or colon.  The empty string is the directory itself.
pub fn rel_ok(p: &str) -> bool {
    if p.is_empty() {
        return true;
    }
    if p.len() > 1024 || !p.bytes().all(|b| (0x20..0x7f).contains(&b) && b != b'\\' && b != b':') {
        return false;
    }
    p.split('/').all(|c| !c.is_empty() && c != "." && c != "..")
}

#[derive(Default, Clone)]
pub struct ReadStat {
    pub reads: u64,
    pub bytes: u64,
    pub nanos: u128,
    pub slowest_nanos: u128,
}

pub struct AppFs {
    root: PathBuf,
    handles: HashMap<u32, (File, String)>,
    next: u32,
    pub stats: HashMap<String, ReadStat>,
    /// Requests that failed: path -> (count, error), so a missing file shows in the run log.
    pub refused: HashMap<String, (u64, i32)>,
}

fn err_name(e: i32) -> &'static str {
    match e {
        E_NOENT => "not found",
        E_ISDIR => "is a directory",
        E_NOTDIR => "not a directory",
        E_INVAL => "invalid path",
        E_BADF => "bad handle",
        E_MFILE => "too many open files",
        _ => "I/O error",
    }
}

fn kind_size_mtime(m: &fs::Metadata) -> (u8, u64, u64) {
    let t = m.modified().ok().and_then(|t| t.duration_since(UNIX_EPOCH).ok()).map(|d| d.as_secs()).unwrap_or(0);
    (if m.is_dir() { TYPE_DIR } else { TYPE_FILE }, if m.is_dir() { 0 } else { m.len() }, t)
}

fn io_err(e: &io::Error) -> i32 {
    match e.kind() {
        io::ErrorKind::NotFound => E_NOENT,
        _ => E_IO,
    }
}

fn path_arg(p: &[u8], at: usize) -> Option<String> {
    let n = *p.get(at)? as usize * 256 + *p.get(at + 1)? as usize;
    let b = p.get(at + 2..at + 2 + n)?;
    if at + 2 + n != p.len() {
        return None;
    }
    String::from_utf8(b.to_vec()).ok()
}

impl AppFs {
    pub fn new(root: &Path) -> io::Result<AppFs> {
        let root = fs::canonicalize(root)?;
        if !root.is_dir() {
            return Err(io::Error::new(io::ErrorKind::InvalidInput, "not a directory"));
        }
        Ok(AppFs { root, handles: HashMap::new(), next: 1, stats: HashMap::new(), refused: HashMap::new() })
    }

    /// The host path for a request path, or an error.  Links are followed only while they stay inside the root.
    pub fn resolve(&self, rel: &str) -> Result<PathBuf, i32> {
        if !rel_ok(rel) {
            return Err(E_INVAL);
        }
        let joined = if rel.is_empty() { self.root.clone() } else { self.root.join(rel) };
        let real = fs::canonicalize(&joined).map_err(|e| io_err(&e))?;
        if !real.starts_with(&self.root) {
            return Err(E_NOENT); // outside the served directory: as if absent
        }
        Ok(real)
    }

    /// One request; returns the reply type and payload, or None for a malformed request (the connection ends).
    pub fn handle(&mut self, t: u8, p: &[u8]) -> Option<(u8, Vec<u8>)> {
        if p.len() < 4 {
            return None;
        }
        let req = &p[..4];
        let mut out = req.to_vec();
        match t {
            T_FS_OPEN => {
                let rel = path_arg(p, 4)?;
                let r = self.resolve(&rel).and_then(|path| {
                    let m = fs::metadata(&path).map_err(|e| io_err(&e))?;
                    if m.is_dir() {
                        return Err(E_ISDIR);
                    }
                    if self.handles.len() >= MAX_HANDLES {
                        return Err(E_MFILE);
                    }
                    let f = File::open(&path).map_err(|e| io_err(&e))?;
                    let h = self.next;
                    self.next = self.next.wrapping_add(1).max(1);
                    self.handles.insert(h, (f, rel.clone()));
                    Ok((h, kind_size_mtime(&m)))
                });
                match r {
                    Ok((h, (k, size, mt))) => {
                        out.extend_from_slice(&(h as i32).to_be_bytes());
                        out.push(k);
                        out.extend_from_slice(&size.to_be_bytes());
                        out.extend_from_slice(&mt.to_be_bytes());
                    }
                    Err(e) => {
                        let r = self.refused.entry(format!("open {rel}")).or_insert((0, e));
                        r.0 += 1;
                        out.extend_from_slice(&e.to_be_bytes());
                        out.extend_from_slice(&[0u8; 17]);
                    }
                }
                Some((T_FS_OPENED, out))
            }
            T_FS_READ => {
                if p.len() != 20 {
                    return None;
                }
                let (h, off, len) = (be32(&p[4..]), be64(&p[8..]), be32(&p[16..]).min(MAX_READ));
                let started = Instant::now();
                let r = match self.handles.get_mut(&h) {
                    None => Err(E_BADF),
                    Some((f, _)) => {
                        let mut buf = vec![0u8; len as usize];
                        let mut got = 0usize;
                        let res = f.seek(SeekFrom::Start(off)).and_then(|_| {
                            while got < buf.len() {
                                let n = f.read(&mut buf[got..])?;
                                if n == 0 {
                                    break;
                                }
                                got += n;
                            }
                            Ok(())
                        });
                        res.map(|_| {
                            buf.truncate(got);
                            buf
                        })
                        .map_err(|e| io_err(&e))
                    }
                };
                match r {
                    Ok(data) => {
                        if let Some((_, name)) = self.handles.get(&h) {
                            let s = self.stats.entry(name.clone()).or_default();
                            let ns = started.elapsed().as_nanos();
                            s.reads += 1;
                            s.bytes += data.len() as u64;
                            s.nanos += ns;
                            s.slowest_nanos = s.slowest_nanos.max(ns);
                        }
                        out.extend_from_slice(&(data.len() as i32).to_be_bytes());
                        out.extend_from_slice(&data);
                    }
                    Err(e) => out.extend_from_slice(&e.to_be_bytes()),
                }
                Some((T_FS_DATA, out))
            }
            T_FS_STAT => {
                let rel = path_arg(p, 4)?;
                match self.resolve(&rel).and_then(|path| fs::metadata(&path).map_err(|e| io_err(&e))) {
                    Ok(m) => {
                        let (k, size, mt) = kind_size_mtime(&m);
                        out.extend_from_slice(&0i32.to_be_bytes());
                        out.push(k);
                        out.extend_from_slice(&size.to_be_bytes());
                        out.extend_from_slice(&mt.to_be_bytes());
                    }
                    Err(e) => {
                        let r = self.refused.entry(format!("stat {rel}")).or_insert((0, e));
                        r.0 += 1;
                        out.extend_from_slice(&e.to_be_bytes());
                        out.extend_from_slice(&[0u8; 17]);
                    }
                }
                Some((T_FS_STATR, out))
            }
            T_FS_LIST => {
                let rel = path_arg(p, 4)?;
                let entries = self.resolve(&rel).and_then(|path| {
                    if !path.is_dir() {
                        return Err(E_NOTDIR);
                    }
                    let mut v = Vec::new();
                    for e in fs::read_dir(&path).map_err(|e| io_err(&e))?.flatten() {
                        let name = e.file_name().to_string_lossy().into_owned();
                        // only entries the hook could name again, and links that stay inside the root
                        let child = if rel.is_empty() { name.clone() } else { format!("{rel}/{name}") };
                        if !rel_ok(&child) {
                            continue;
                        }
                        let Ok(real) = self.resolve(&child) else { continue };
                        let Ok(m) = fs::metadata(&real) else { continue };
                        let (k, size, _) = kind_size_mtime(&m);
                        v.push((name, k, size));
                    }
                    v.sort();
                    Ok(v)
                });
                match entries {
                    Ok(v) => {
                        out.extend_from_slice(&0i32.to_be_bytes());
                        let mut body = Vec::new();
                        let (mut n, mut truncated) = (0u32, 0u8);
                        for (name, k, size) in v {
                            let need = 1 + 8 + 2 + name.len();
                            if out.len() + 5 + body.len() + need > MAX_FRAME as usize {
                                truncated = 1;
                                break;
                            }
                            body.push(k);
                            body.extend_from_slice(&size.to_be_bytes());
                            body.extend_from_slice(&(name.len() as u16).to_be_bytes());
                            body.extend_from_slice(name.as_bytes());
                            n += 1;
                        }
                        out.push(truncated);
                        out.extend_from_slice(&n.to_be_bytes());
                        out.extend_from_slice(&body);
                    }
                    Err(e) => {
                        let r = self.refused.entry(format!("list {rel}")).or_insert((0, e));
                        r.0 += 1;
                        out.extend_from_slice(&e.to_be_bytes());
                        out.extend_from_slice(&[0u8; 5]);
                    }
                }
                Some((T_FS_LISTR, out))
            }
            T_FS_CLOSE => {
                if p.len() != 8 {
                    return None;
                }
                let rc = if self.handles.remove(&be32(&p[4..])).is_some() { 0 } else { E_BADF };
                out.extend_from_slice(&rc.to_be_bytes());
                Some((T_FS_CLOSED, out))
            }
            _ => None,
        }
    }

    /// Per-file read totals, slowest total first, at most `limit` lines; then the refused requests (at most `limit`).
    pub fn summary(&self, limit: usize) -> Vec<String> {
        let mut lines = self.read_summary(limit);
        let mut r: Vec<_> = self.refused.iter().collect();
        r.sort_by(|a, b| b.1 .0.cmp(&a.1 .0).then(a.0.cmp(b.0)));
        if !r.is_empty() {
            lines.push(format!("app-home refused {} distinct request(s):", r.len()));
        }
        for (what, (n, e)) in r.into_iter().take(limit) {
            lines.push(format!("app-home refused {what}: {} ({n} time(s))", err_name(*e)));
        }
        lines
    }

    fn read_summary(&self, limit: usize) -> Vec<String> {
        let mut v: Vec<_> = self.stats.iter().collect();
        v.sort_by(|a, b| b.1.nanos.cmp(&a.1.nanos).then(a.0.cmp(b.0)));
        v.into_iter()
            .take(limit)
            .map(|(name, s)| {
                format!(
                    "app-home read {name}: {} reads, {} bytes, {:.1} ms total, slowest {:.1} ms",
                    s.reads,
                    s.bytes,
                    s.nanos as f64 / 1e6,
                    s.slowest_nanos as f64 / 1e6
                )
            })
            .collect()
    }
}

/// One tagged frame from any stream: header, payload, tag.
pub fn read_tagged<S: Read>(s: &mut S) -> io::Result<(u8, Vec<u8>, [u8; TAG])> {
    let mut h = [0u8; 9];
    s.read_exact(&mut h)?;
    let n = be32(&h[5..]);
    if be32(&h) != MAGIC || n > MAX_FRAME {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "bad frame"));
    }
    let mut p = vec![0u8; n as usize];
    s.read_exact(&mut p)?;
    let mut tag = [0u8; TAG];
    s.read_exact(&mut tag)?;
    Ok((h[4], p, tag))
}

fn write_tagged<S: Write>(s: &mut S, kr: &[u8; 32], seq: u32, t: u8, p: &[u8]) -> io::Result<()> {
    let mut f = proto::frame_bytes(t, p);
    f.extend_from_slice(&proto::tag(kr, DIR_FS_HOST, seq, t, p));
    s.write_all(&f)
}

/// Serves a file connection whose first frame (FS_HELLO) was already read; returns when the hook closes it or sends
/// something invalid.  `hello` is that first frame's payload and tag.
pub fn serve<S: Read + Write>(s: &mut S, kr: &[u8; 32], run: u32, fs: &mut AppFs, hello: (&[u8], &[u8; TAG])) -> io::Result<()> {
    let (p, tag) = hello;
    if p.len() != 4 || be32(p) != run || !proto::tag_ok(kr, DIR_FS, 0, T_FS_HELLO, p, tag) {
        return Err(io::Error::new(io::ErrorKind::PermissionDenied, "FS_HELLO not authenticated for this run"));
    }
    write_tagged(s, kr, 0, T_FS_HELLO_OK, &run.to_be_bytes())?;
    let mut seq = 1u32;
    loop {
        let (t, p, tag) = match read_tagged(s) {
            Ok(f) => f,
            Err(e) if e.kind() == io::ErrorKind::UnexpectedEof => return Ok(()),
            Err(e) => return Err(e),
        };
        if !proto::tag_ok(kr, DIR_FS, seq, t, &p, &tag) {
            return Err(io::Error::new(io::ErrorKind::PermissionDenied, "request not authenticated"));
        }
        let Some((rt, reply)) = fs.handle(t, &p) else {
            return Err(io::Error::new(io::ErrorKind::InvalidData, "malformed request"));
        };
        write_tagged(s, kr, seq, rt, &reply)?;
        seq = seq.wrapping_add(1);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tree() -> (PathBuf, AppFs) {
        let base = std::env::temp_dir().join(format!("appfs-{}-{}", std::process::id(), rand_suffix()));
        fs::create_dir_all(base.join("Data/sub")).unwrap();
        fs::write(base.join("Data/a.bin"), (0..=255u8).collect::<Vec<_>>()).unwrap();
        fs::write(base.join("Mossbrook.ini"), b"x=1\n").unwrap();
        let fs = AppFs::new(&base).unwrap();
        (base, fs)
    }

    fn rand_suffix() -> u128 {
        std::time::SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos()
    }

    fn req(t: u8, body: &[u8]) -> (u8, Vec<u8>) {
        let mut p = 7u32.to_be_bytes().to_vec();
        p.extend_from_slice(body);
        (t, p)
    }

    fn path(p: &str) -> Vec<u8> {
        let mut v = (p.len() as u16).to_be_bytes().to_vec();
        v.extend_from_slice(p.as_bytes());
        v
    }

    #[test]
    fn rel_paths() {
        assert!(rel_ok("") && rel_ok("Data/a.bin") && rel_ok("Mossbrook.ini"));
        for bad in ["/abs", "a/../b", "..", "a//b", "a/./b", "a\\b", "c:x", "a/"] {
            assert!(!rel_ok(bad), "{bad}");
        }
    }

    #[test]
    fn open_read_close() {
        let (_b, mut fs) = tree();
        let (t, p) = req(T_FS_OPEN, &path("Data/a.bin"));
        let (rt, r) = fs.handle(t, &p).unwrap();
        assert_eq!(rt, T_FS_OPENED);
        assert_eq!(&r[..4], &7u32.to_be_bytes());
        let h = be32(&r[4..]);
        assert!(h as i32 > 0 && r[8] == TYPE_FILE && be64(&r[9..]) == 256);
        let mut rd = h.to_be_bytes().to_vec();
        rd.extend_from_slice(&250u64.to_be_bytes());
        rd.extend_from_slice(&100u32.to_be_bytes());
        let (t, p) = req(T_FS_READ, &rd);
        let (rt, r) = fs.handle(t, &p).unwrap();
        assert_eq!(rt, T_FS_DATA);
        assert_eq!(be32(&r[4..]), 6, "a short read at the end");
        assert_eq!(&r[8..], &[250, 251, 252, 253, 254, 255]);
        assert_eq!(fs.stats["Data/a.bin"].bytes, 6);
        let (t, p) = req(T_FS_CLOSE, &h.to_be_bytes());
        assert_eq!(be32(&fs.handle(t, &p).unwrap().1[4..]), 0);
        let (t, p) = req(T_FS_CLOSE, &h.to_be_bytes());
        assert_eq!(be32(&fs.handle(t, &p).unwrap().1[4..]) as i32, E_BADF, "closed twice");
    }

    #[test]
    fn refusals() {
        let (b, mut fs) = tree();
        for (p, want) in [("Data/none", E_NOENT), ("Data", E_ISDIR), ("../x", E_INVAL), ("/etc/passwd", E_INVAL)] {
            let (t, q) = req(T_FS_OPEN, &path(p));
            assert_eq!(be32(&fs.handle(t, &q).unwrap().1[4..]) as i32, want, "{p}");
        }
        // a link that leaves the served directory is treated as absent
        let outside = b.parent().unwrap().join(format!("appfs-outside-{}", rand_suffix()));
        fs::write(&outside, b"secret").unwrap();
        #[cfg(unix)]
        {
            std::os::unix::fs::symlink(&outside, b.join("Data/escape")).unwrap();
            let (t, q) = req(T_FS_OPEN, &path("Data/escape"));
            assert_eq!(be32(&fs.handle(t, &q).unwrap().1[4..]) as i32, E_NOENT);
        }
        let _ = fs::remove_file(outside);
        assert!(fs.handle(T_FS_READ, &[0, 0, 0, 1]).is_none(), "a malformed request ends the connection");
        let s = fs.summary(20).join("\n");
        assert!(s.contains("app-home refused open Data/none: not found (1 time(s))"), "{s}");
        assert!(s.contains("app-home refused open ../x: invalid path"), "{s}");
    }

    #[test]
    fn stat_and_list() {
        let (_b, mut fs) = tree();
        let (t, q) = req(T_FS_STAT, &path("Mossbrook.ini"));
        let r = fs.handle(t, &q).unwrap().1;
        assert!(be32(&r[4..]) == 0 && r[8] == TYPE_FILE && be64(&r[9..]) == 4);
        let (t, q) = req(T_FS_LIST, &path(""));
        let r = fs.handle(t, &q).unwrap().1;
        assert_eq!(be32(&r[4..]), 0);
        assert_eq!(r[8], 0, "not truncated");
        assert_eq!(be32(&r[9..]), 2, "Data and Mossbrook.ini");
        assert_eq!(r[13], TYPE_DIR, "sorted: Data first");
        let (t, q) = req(T_FS_LIST, &path("Mossbrook.ini"));
        assert_eq!(be32(&fs.handle(t, &q).unwrap().1[4..]) as i32, E_NOTDIR);
    }

    #[test]
    fn serve_authenticates_and_answers_in_sequence() {
        let (_b, mut fs) = tree();
        let kr = [9u8; 32];
        let run = 77u32;
        let hello = run.to_be_bytes();
        let hello_tag = proto::tag(&kr, DIR_FS, 0, T_FS_HELLO, &hello);
        // the hook's side: one STAT request with sequence 1
        let mut input = Vec::new();
        let (t, p) = req(T_FS_STAT, &path("Mossbrook.ini"));
        input.extend_from_slice(&proto::frame_bytes(t, &p));
        input.extend_from_slice(&proto::tag(&kr, DIR_FS, 1, t, &p));
        let mut s = Duplex { input: io::Cursor::new(input), output: Vec::new() };
        serve(&mut s, &kr, run, &mut fs, (&hello, &hello_tag)).unwrap();
        let mut out = io::Cursor::new(s.output);
        let (t0, p0, g0) = read_tagged(&mut out).unwrap();
        assert!(t0 == T_FS_HELLO_OK && proto::tag_ok(&kr, DIR_FS_HOST, 0, t0, &p0, &g0));
        let (t1, p1, g1) = read_tagged(&mut out).unwrap();
        assert!(t1 == T_FS_STATR && proto::tag_ok(&kr, DIR_FS_HOST, 1, t1, &p1, &g1));
        // a hello for another run, or under the wrong key, is refused
        let mut s2 = Duplex { input: io::Cursor::new(Vec::new()), output: Vec::new() };
        assert!(serve(&mut s2, &kr, run + 1, &mut fs, (&hello, &hello_tag)).is_err());
        assert!(serve(&mut s2, &[1u8; 32], run, &mut fs, (&hello, &hello_tag)).is_err());
        assert!(s2.output.is_empty(), "nothing is answered to an unauthenticated hello");
    }

    struct Duplex {
        input: io::Cursor<Vec<u8>>,
        output: Vec<u8>,
    }
    impl Read for Duplex {
        fn read(&mut self, b: &mut [u8]) -> io::Result<usize> {
            self.input.read(b)
        }
    }
    impl Write for Duplex {
        fn write(&mut self, b: &[u8]) -> io::Result<usize> {
            self.output.write(b)
        }
        fn flush(&mut self) -> io::Result<()> {
            Ok(())
        }
    }
}
