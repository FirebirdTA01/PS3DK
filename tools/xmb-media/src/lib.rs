//! xmb-media — validate and convert the XMB image assets of a PS3 package.
//!
//! The XMB shows a few standard pictures next to every game/app entry:
//! the icon (ICON0.PNG), a 16:9 overlay (PIC0.PNG), a background
//! (PIC1.PNG) and a 4:3-screen overlay (PIC2.PNG).  Each has one exact
//! pixel size; the tool checks real files against those sizes and converts
//! common inputs (PNG, JPEG, BMP) to conforming PNGs.
//!
//! See README.md for the format sources and the one place where public
//! sources disagree (PIC2).

pub mod audio;
#[cfg(feature = "gui")]
pub mod gui;
pub mod layout;
#[cfg(feature = "gui")]
pub mod preview;

use std::fs::File;
use std::io::BufReader;
use std::path::{Path, PathBuf};

use anyhow::{bail, Context, Result};
use image::GenericImageView;

/// What one XMB asset slot is, for the GUI's asset list: the file name the
/// XMB uses, the rule it must satisfy, and whether the tool can preview it
/// yet.  The audio and video slots (SND0.AT3, ICON1.PAM) are listed as
/// "not previewed yet" — the tool reports their presence and size, but does
/// not decode them.
pub const SLOTS: [(&str, AssetKind); 6] = [
    ("ICON0.PNG", AssetKind::Image(320, 176)),
    ("ICON1.PAM", AssetKind::Video(2_516_582)),
    ("SND0.AT3", AssetKind::Audio(2_516_582)),
    ("PIC0.PNG", AssetKind::Image(1000, 560)),
    ("PIC1.PNG", AssetKind::Image(1920, 1080)),
    ("PIC2.PNG", AssetKind::Image(310, 250)),
];

/// What one slot holds, and the rule the tool checks against.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AssetKind {
    /// A picture with one exact pixel size.
    Image(u32, u32),
    /// A sound file with a size ceiling (bytes), not a fixed size.
    Audio(u64),
    /// A video file with a size ceiling (bytes), not a fixed size.
    Video(u64),
}

/// The rule for one slot name, case-insensitively.
pub fn slot_rule(name: &str) -> Option<AssetKind> {
    let want = stem(name);
    SLOTS
        .iter()
        .find(|(n, _)| stem(n).eq_ignore_ascii_case(&want))
        .map(|(_, kind)| *kind)
}

/// The XMB image assets, in XMB display order, with the pixel size each
/// one must have.  Sizes come from the public XMB content-information
/// documentation cited in README.md.
pub const ASSETS: [(&str, u32, u32); 4] = [
    ("ICON0.PNG", 320, 176),
    ("PIC0.PNG", 1000, 560),
    ("PIC1.PNG", 1920, 1080),
    ("PIC2.PNG", 310, 250),
];

/// One asset found on disk, with what was measured against what was
/// expected.
#[derive(Debug)]
pub struct AssetReport {
    /// File name as the XMB knows it (ICON0.PNG, ...).
    pub name: &'static str,
    /// Path the file was read from.
    pub path: PathBuf,
    /// Measured width in pixels.
    pub width: u32,
    /// Measured height in pixels.
    pub height: u32,
    /// PNG colour type of the encoded file, as an integer 0-6.
    pub color_type: u8,
    /// Bits per channel of the stored PNG.
    pub bit_depth: u8,
    /// Whether the stored PNG carries an alpha channel.
    pub has_alpha: bool,
    /// Expected width (the XMB rule for this asset).
    pub expected_width: u32,
    /// Expected height (the XMB rule for this asset).
    pub expected_height: u32,
    /// Failure messages; empty when the asset conforms.
    pub problems: Vec<String>,
}

impl AssetReport {
    /// True when the asset satisfies every XMB rule.
    pub fn ok(&self) -> bool {
        self.problems.is_empty()
    }
}

/// The XMB rule for one named asset: its exact pixel size.  Accepts the
/// bare stem (ICON0) or the file name (ICON0.PNG), any case.
pub fn asset_rule(name: &str) -> Option<(&'static str, u32, u32)> {
    let want = stem(name);
    ASSETS
        .iter()
        .find(|(n, _, _)| stem(n).eq_ignore_ascii_case(&want))
        .map(|(n, w, h)| (*n, *w, *h))
}

/// The file name without its extension, case-insensitively, upper-cased for
/// comparison.  Accepts .PNG, .png, .Png, any other extension (so a file
/// named ICON0.JPG is still recognised as the ICON0 asset, and reported as
/// the wrong format), and no extension at all.
fn stem(name: &str) -> String {
    match name.rfind('.') {
        Some(i) => name[..i].to_ascii_uppercase(),
        None => name.to_ascii_uppercase(),
    }
}

/// Measure a file on disk against the rule for its XMB name.  The file name
/// (not the path) selects the rule; files whose name is not one of the four
/// XMB assets are reported with the problems the caller decides about.
pub fn inspect(path: &Path) -> Result<AssetReport> {
    let file_name = path
        .file_name()
        .and_then(|s| s.to_str())
        .context("asset path has no file name")?;
    let rule = asset_rule(file_name).with_context(|| {
        format!(
            "{} is not an XMB image asset (ICON0/PIC0/PIC1/PIC2)",
            path.display()
        )
    })?;
    let (name, exp_w, exp_h) = rule;

    let reader = image::ImageReader::open(path)
        .with_context(|| format!("cannot read {}", path.display()))?
        .with_guessed_format()
        .with_context(|| format!("cannot identify {}", path.display()))?;
    let format = reader.format();
    let img = reader
        .decode()
        .with_context(|| format!("cannot decode {}", path.display()))?;
    let (width, height) = img.dimensions();

    // The XMB rule is an exact size and a PNG file.  The colour type and
    // bit depth of the stored PNG are reported; whether they must be one
    // specific value is not fixed by the public sources (see README.md).
    let mut problems = Vec::new();
    match format {
        Some(f) if format_eq_png(f) => {}
        Some(f) => problems.push(format!(
            "{}: format is {}, not PNG",
            path.display(),
            format_name(f)
        )),
        None => problems.push(format!(
            "{}: format could not be identified",
            path.display()
        )),
    }
    if width != exp_w || height != exp_h {
        problems.push(format!(
            "{}: {}x{}, expected {}x{}",
            path.display(),
            width,
            height,
            exp_w,
            exp_h
        ));
    }

    // Colour type / bit depth / alpha are read from the PNG structure when
    // the file is a PNG; image::io::Reader does not expose them after
    // decode, so re-read the header for the check.
    let (color_type, bit_depth, has_alpha) = png_header_info(path)?;

    Ok(AssetReport {
        name,
        path: path.to_path_buf(),
        width,
        height,
        color_type,
        bit_depth,
        has_alpha,
        expected_width: exp_w,
        expected_height: exp_h,
        problems,
    })
}

/// Collect the XMB asset files present in a directory, check each one, and
/// report.  Missing assets are not a failure: the XMB only requires
/// ICON0.PNG, and a package may ship any subset.
pub fn check_dir(dir: &Path) -> Result<Vec<AssetReport>> {
    let mut reports = Vec::new();
    let entries = std::fs::read_dir(dir)
        .with_context(|| format!("cannot read directory {}", dir.display()))?;
    let mut paths: Vec<PathBuf> = entries
        .filter_map(|e| e.ok())
        .map(|e| e.path())
        .filter(|p| p.is_file())
        .collect();
    paths.sort();
    for path in paths {
        let name = path
            .file_name()
            .and_then(|s| s.to_str())
            .unwrap_or_default()
            .to_string();
        if asset_rule(&name).is_none() {
            continue;
        }
        reports.push(inspect(&path)?);
    }
    Ok(reports)
}

/// One line of the GUI's asset list: the slot's file name, what was found,
/// and whether the slot is satisfied.  A slot the tool does not decode yet
/// (SND0.AT3, ICON1.PAM) is reported as present/not present with its rule,
/// never as a failure.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AssetRow {
    /// File name as the XMB knows it.
    pub name: &'static str,
    /// The rule the slot must satisfy, for the tooltip.
    pub rule: String,
    /// What was found: "320x176", "1024 bytes", "missing" or "not a
    /// readable picture".
    pub found: String,
    /// True when the slot is satisfied and the tool can say so; false when
    /// it is missing or wrong.
    pub ok: bool,
    /// False when the file is not there at all.  A missing file is reported
    /// but does not fail a check run: the XMB only requires ICON0.PNG.
    pub present: bool,
    /// False for the slots the tool does not decode yet.
    pub decoded: bool,
}

impl std::fmt::Display for AssetRow {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        if self.decoded {
            write!(f, "{}: {} (expected {})", self.name, self.found, self.rule)
        } else {
            write!(
                f,
                "{}: {} (rule {}, not previewed yet)",
                self.name, self.found, self.rule
            )
        }
    }
}

/// The asset list for a directory: one row per slot in [`SLOTS`], in order.
pub fn asset_rows(dir: &Path) -> Vec<AssetRow> {
    SLOTS
        .iter()
        .map(|(name, kind)| row_for(name, *kind, dir))
        .collect()
}

/// The rows for the slots the tool checks against an exact pixel size.
pub fn image_rows(dir: &Path) -> Vec<AssetRow> {
    asset_rows(dir)
        .into_iter()
        .filter(|row| row.decoded)
        .collect()
}

fn row_for(name: &'static str, kind: AssetKind, dir: &Path) -> AssetRow {
    let path = dir.join(name);
    let rule = match kind {
        AssetKind::Image(w, h) => format!("{}x{}", w, h),
        AssetKind::Audio(max) | AssetKind::Video(max) => format!("at most {} bytes", max),
    };
    // Whether the tool decodes this slot's content yet: only the pictures.
    let decoded = matches!(kind, AssetKind::Image(_, _));
    let meta = match std::fs::metadata(&path) {
        Ok(m) => m,
        Err(_) => {
            return AssetRow {
                name,
                rule,
                found: "missing".to_string(),
                ok: false,
                present: false,
                decoded,
            }
        }
    };
    let len = meta.len();
    let (found, ok) = match kind {
        AssetKind::Image(exp_w, exp_h) => match image::image_dimensions(&path) {
            Ok((w, h)) => {
                let ok = w == exp_w && h == exp_h;
                (format!("{}x{}", w, h), ok)
            }
            Err(_) => (format!("{} bytes, not a readable picture", len), false),
        },
        // The audio and video slots are listed, not decoded: presence is
        // all the tool can say about them yet.
        AssetKind::Audio(_) | AssetKind::Video(_) => (format!("{} bytes", len), true),
    };
    AssetRow {
        name,
        rule,
        found,
        ok,
        present: true,
        decoded,
    }
}

/// Convert an input image (PNG, JPEG or BMP) to the exact size of the named
/// XMB asset and write it as a PNG.  The input is scaled to fit the asset's
/// aspect ratio and centre-cropped if its own aspect differs, so the output
/// is always exactly the XMB size.  The source's alpha state is kept: an
/// RGB source produces an RGB PNG (colour type 2), an RGBA source an RGBA
/// PNG (colour type 6).  `force_alpha` upgrades an RGB source to RGBA.
/// The output path must end in .png (case-insensitive): the XMB assets are
/// PNG files, and writing JPEG or BMP bytes under a .png name would hand
/// the package a file the XMB cannot load.
pub fn convert(input: &Path, asset: &str, output: &Path, force_alpha: bool) -> Result<()> {
    let (_name, w, h) = asset_rule(asset).with_context(|| format!("unknown asset '{}'", asset))?;
    let ext_ok = output
        .extension()
        .map(|e| e.eq_ignore_ascii_case("png"))
        .unwrap_or(false);
    if !ext_ok {
        bail!(
            "{}: output must be a .png file (the XMB assets are PNG)",
            output.display()
        );
    }
    let img = image::open(input).with_context(|| format!("cannot open {}", input.display()))?;
    let keep_alpha = force_alpha || img.color().has_alpha();
    let fitted = fit_to(img, w, h, keep_alpha);
    if let Some(parent) = output.parent() {
        if !parent.as_os_str().is_empty() {
            std::fs::create_dir_all(parent)
                .with_context(|| format!("cannot create {}", parent.display()))?;
        }
    }
    let mut file =
        File::create(output).with_context(|| format!("cannot create {}", output.display()))?;
    let mut writer = std::io::BufWriter::new(&mut file);
    use image::ImageEncoder;
    use std::io::Write;
    image::codecs::png::PngEncoder::new(&mut writer)
        .write_image(
            fitted.as_bytes(),
            w,
            h,
            image::ExtendedColorType::from(fitted.color()),
        )
        .with_context(|| format!("cannot write {}", output.display()))?;
    writer.flush().context("cannot flush PNG")?;
    Ok(())
}

/// Scale `img` to cover (w, h) keeping its aspect ratio, then crop the
/// longer axis so the result is exactly (w, h).  The result keeps the
/// source's channel layout unless `force_alpha` asks for RGBA.
fn fit_to(img: image::DynamicImage, w: u32, h: u32, force_alpha: bool) -> image::DynamicImage {
    let (sw, sh) = (img.width(), img.height());
    if sw == 0 || sh == 0 {
        return image::DynamicImage::ImageRgba8(image::RgbaImage::new(w, h));
    }
    // Cover-scale: the smaller of the two scale factors would letterbox; the
    // larger fills and crops, which is what an exact-size asset needs.
    let scale = (w as f64 / sw.max(1) as f64).max(h as f64 / sh.max(1) as f64);
    let nw = ((sw as f64) * scale).round().max(1.0) as u32;
    let nh = ((sh as f64) * scale).round().max(1.0) as u32;
    // resize_exact keeps the source's concrete channel layout (RGB stays RGB,
    // RGBA stays RGBA); force_alpha upgrades to RGBA first.
    let scaled = if force_alpha {
        image::DynamicImage::ImageRgba8(img.to_rgba8())
    } else {
        img
    }
    .resize_exact(nw, nh, image::imageops::FilterType::Lanczos3);
    let x = (nw.saturating_sub(w)) / 2;
    let y = (nh.saturating_sub(h)) / 2;
    scaled.crop_imm(x, y, w, h)
}

/// Place the assets that exist in `dir` into the package root next to
/// PARAM.SFO, using the XMB file names.  Assets whose name is not one of
/// the four are copied through unchanged (language-specific variants like
/// PIC0_00.PNG are kept as-is).  An existing file in the target is refused
/// unless `force` is set.
pub fn layout(dir: &Path, package_root: &Path, force: bool) -> Result<Vec<PathBuf>> {
    if !package_root.exists() {
        std::fs::create_dir_all(package_root)
            .with_context(|| format!("cannot create {}", package_root.display()))?;
    }
    let entries =
        std::fs::read_dir(dir).with_context(|| format!("cannot read {}", dir.display()))?;
    let mut placed = Vec::new();
    for entry in entries.filter_map(|e| e.ok()) {
        let path = entry.path();
        if !path.is_file() {
            continue;
        }
        let name = path
            .file_name()
            .and_then(|s| s.to_str())
            .unwrap_or_default()
            .to_string();
        let target_name = name.to_uppercase();
        let target = package_root.join(target_name);
        if target.exists() && !force {
            bail!(
                "{} already exists in {} (pass --force to overwrite)",
                target.display(),
                package_root.display()
            );
        }
        // Copying a file onto itself would truncate it to zero bytes (the
        // destination is opened before the source is read); skip it instead.
        if same_file(&path, &target) {
            continue;
        }
        std::fs::copy(&path, &target)
            .with_context(|| format!("cannot copy {} to {}", path.display(), target.display()))?;
        placed.push(target);
    }
    placed.sort();
    Ok(placed)
}

fn format_eq_png(format: image::ImageFormat) -> bool {
    matches!(format, image::ImageFormat::Png)
}
/// True when two paths name the same file on disk: the same inode on
/// Unix, the same file index on Windows (same-file crate).  No size or
/// mtime heuristic: two different files can share both.
fn same_file(a: &Path, b: &Path) -> bool {
    same_file::is_same_file(a, b).unwrap_or(false)
}
fn format_name(format: image::ImageFormat) -> &'static str {
    match format {
        image::ImageFormat::Png => "PNG",
        image::ImageFormat::Jpeg => "JPEG",
        image::ImageFormat::Bmp => "BMP",
        image::ImageFormat::Gif => "GIF",
        image::ImageFormat::Tiff => "TIFF",
        image::ImageFormat::WebP => "WebP",
        _ => "other",
    }
}

/// Read the PNG colour type, bit depth and alpha presence straight from the
/// file header (IHDR), without decoding.  Returns (0, 0, false) for a file
/// that is not a PNG.
fn png_header_info(path: &Path) -> Result<(u8, u8, bool)> {
    let file = File::open(path).with_context(|| format!("cannot read {}", path.display()))?;
    let mut buf = BufReader::new(file);
    let mut sig = [0u8; 8];
    use std::io::Read;
    buf.read_exact(&mut sig)?;
    if sig != [137, 80, 78, 71, 13, 10, 26, 10] {
        return Ok((0, 0, false));
    }
    // IHDR is the first chunk: length(4) "IHDR"(4) data(13) crc(4).
    let mut len = [0u8; 4];
    buf.read_exact(&mut len)?;
    let len = u32::from_be_bytes(len);
    if len != 13 {
        bail!("{}: unexpected first PNG chunk length", path.display());
    }
    let mut kind = [0u8; 4];
    buf.read_exact(&mut kind)?;
    if &kind != b"IHDR" {
        bail!("{}: first PNG chunk is not IHDR", path.display());
    }
    let mut ihdr = vec![0u8; 13];
    buf.read_exact(&mut ihdr)?;
    let color_type = ihdr[9];
    let bit_depth = ihdr[8];
    let has_alpha = matches!(color_type, 4 | 6);
    Ok((color_type, bit_depth, has_alpha))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tmpdir(tag: &str) -> PathBuf {
        use std::sync::atomic::{AtomicU32, Ordering};
        static COUNTER: AtomicU32 = AtomicU32::new(0);
        let n = COUNTER.fetch_add(1, Ordering::Relaxed);
        let dir = std::env::temp_dir().join(format!(
            "xmb-media-test-{}-{}-{}",
            std::process::id(),
            tag,
            n
        ));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn write_png(path: &Path, w: u32, h: u32, color: image::Rgba<u8>) {
        let img = image::DynamicImage::ImageRgba8(image::RgbaImage::from_pixel(w, h, color));
        img.save(path).unwrap();
    }

    #[test]
    fn asset_rule_finds_each_known_name() {
        for (name, w, h) in ASSETS {
            let rule = asset_rule(name).expect(name);
            assert_eq!(rule.1, w);
            assert_eq!(rule.2, h);
        }
        assert!(asset_rule("PIC9.PNG").is_none());
        assert!(asset_rule("icon0.png").is_some());
    }

    #[test]
    fn slot_rule_knows_the_audio_and_video_slots() {
        assert_eq!(slot_rule("SND0.AT3"), Some(AssetKind::Audio(2_516_582)));
        assert_eq!(slot_rule("snd0.at3"), Some(AssetKind::Audio(2_516_582)));
        assert_eq!(slot_rule("ICON1.PAM"), Some(AssetKind::Video(2_516_582)));
        assert_eq!(slot_rule("ICON0.PNG"), Some(AssetKind::Image(320, 176)));
        assert_eq!(slot_rule("SND9.AT3"), None);
    }

    #[test]
    fn asset_rows_list_every_slot_with_its_rule() {
        let dir = tmpdir("rows");
        let rows = asset_rows(&dir);
        assert_eq!(rows.len(), SLOTS.len());
        // In SLOTS order, each with the rule the GUI shows in the tooltip.
        for (row, (name, _)) in rows.iter().zip(SLOTS.iter()) {
            assert_eq!(row.name, *name);
        }
        let icon = rows.iter().find(|r| r.name == "ICON0.PNG").unwrap();
        assert_eq!(icon.rule, "320x176");
        assert_eq!(icon.found, "missing");
        assert!(!icon.ok);
        assert!(icon.decoded);
        // The audio and video slots are listed, not decoded.
        for name in ["SND0.AT3", "ICON1.PAM"] {
            let row = rows.iter().find(|r| r.name == name).unwrap();
            assert!(row.rule.contains("2516582"), "{:?}", row);
            assert_eq!(row.found, "missing");
            assert!(!row.decoded, "{} is not decoded yet", name);
            assert!(!row.ok, "{} is missing", name);
        }
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn asset_rows_measure_what_is_present() {
        let dir = tmpdir("rows-present");
        write_png(
            &dir.join("ICON0.PNG"),
            320,
            176,
            image::Rgba([0, 0, 0, 255]),
        );
        write_png(
            &dir.join("PIC1.PNG"),
            1921,
            1080,
            image::Rgba([0, 0, 0, 255]),
        );
        std::fs::write(dir.join("SND0.AT3"), vec![0u8; 1024]).unwrap();
        let rows = asset_rows(&dir);
        let icon = rows.iter().find(|r| r.name == "ICON0.PNG").unwrap();
        assert!(icon.ok, "{:?}", icon);
        assert_eq!(icon.found, "320x176");
        let pic1 = rows.iter().find(|r| r.name == "PIC1.PNG").unwrap();
        assert!(!pic1.ok, "a wrong-size PIC1 is reported");
        assert_eq!(pic1.found, "1921x1080");
        assert_eq!(pic1.rule, "1920x1080");
        let snd = rows.iter().find(|r| r.name == "SND0.AT3").unwrap();
        assert_eq!(snd.found, "1024 bytes");
        assert!(snd.ok);
        assert!(!snd.decoded);
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn conforming_icon_passes() {
        let dir = tmpdir("icon");
        let p = dir.join("ICON0.PNG");
        write_png(&p, 320, 176, image::Rgba([1, 2, 3, 255]));
        let report = inspect(&p).unwrap();
        assert!(report.ok(), "{:?}", report.problems);
        assert_eq!(report.width, 320);
        assert_eq!(report.height, 176);
        assert!(report.has_alpha);
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn wrong_size_fails() {
        let dir = tmpdir("badsize");
        let p = dir.join("ICON0.PNG");
        write_png(&p, 321, 176, image::Rgba([1, 2, 3, 255]));
        let report = inspect(&p).unwrap();
        assert!(!report.ok());
        assert!(report.problems.iter().any(|m| m.contains("321x176")));
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn jpeg_input_is_flagged_as_not_png() {
        let dir = tmpdir("jpeg");
        let p = dir.join("ICON0.PNG");
        let img = image::DynamicImage::ImageRgba8(image::RgbaImage::from_pixel(
            320,
            176,
            image::Rgba([1, 2, 3, 255]),
        ));
        img.save_with_format(&p, image::ImageFormat::Jpeg).unwrap();
        let report = inspect(&p).unwrap();
        assert!(!report.ok());
        assert!(report.problems.iter().any(|m| m.contains("not PNG")));
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn check_dir_finds_only_xmb_assets() {
        let dir = tmpdir("dirscan");
        write_png(
            &dir.join("ICON0.PNG"),
            320,
            176,
            image::Rgba([0, 0, 0, 255]),
        );
        write_png(
            &dir.join("PIC1.PNG"),
            1920,
            1080,
            image::Rgba([0, 0, 0, 255]),
        );
        write_png(&dir.join("OTHER.PNG"), 10, 10, image::Rgba([0, 0, 0, 255]));
        let reports = check_dir(&dir).unwrap();
        assert_eq!(reports.len(), 2);
        assert!(reports.iter().all(|r| r.ok()));
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn check_dir_matches_mixed_case_names() {
        let dir = tmpdir("dirscan-mixedcase");
        // Wrong size, mixed-case extension: must be found and failed.
        write_png(
            &dir.join("ICON0.Png"),
            321,
            176,
            image::Rgba([0, 0, 0, 255]),
        );
        let reports = check_dir(&dir).unwrap();
        assert_eq!(reports.len(), 1, "{:?}", reports);
        assert!(!reports[0].ok());
        assert!(reports[0].problems.iter().any(|m| m.contains("321x176")));
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn check_dir_reports_non_png_asset_as_wrong_format() {
        let dir = tmpdir("dirscan-jpg");
        // A JPEG named ICON0.JPG: found (name matches) but wrong format.
        let img = image::DynamicImage::ImageRgb8(image::RgbImage::from_pixel(
            320,
            176,
            image::Rgb([1, 2, 3]),
        ));
        img.save_with_format(dir.join("ICON0.JPG"), image::ImageFormat::Jpeg)
            .unwrap();
        let reports = check_dir(&dir).unwrap();
        assert_eq!(reports.len(), 1, "{:?}", reports);
        assert!(!reports[0].ok());
        assert!(reports[0].problems.iter().any(|m| m.contains("not PNG")));
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn convert_refuses_non_png_output() {
        let dir = tmpdir("conv-notpng");
        let src = dir.join("src.png");
        write_png(&src, 640, 352, image::Rgba([1, 2, 3, 255]));
        for bad in ["out.jpg", "out.bmp", "out"] {
            let out = dir.join(bad);
            let err = convert(&src, "ICON0.PNG", &out, false).unwrap_err();
            assert!(format!("{:?}", err).contains(".png"), "{}: {:?}", bad, err);
            assert!(!out.exists(), "{} was created", bad);
        }
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn convert_writes_png_signature() {
        let dir = tmpdir("conv-sig");
        let src = dir.join("src.bmp");
        let img = image::DynamicImage::ImageRgb8(image::RgbImage::from_pixel(
            640,
            352,
            image::Rgb([1, 2, 3]),
        ));
        img.save_with_format(&src, image::ImageFormat::Bmp).unwrap();
        let out = dir.join("ICON0.PNG");
        convert(&src, "ICON0.PNG", &out, false).unwrap();
        let data = std::fs::read(&out).unwrap();
        assert_eq!(&data[0..8], &[137, 80, 78, 71, 13, 10, 26, 10]);
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn layout_same_file_is_not_truncated() {
        let dir = tmpdir("layout-samefile");
        // Source directory IS the package root: copying a file onto itself
        // must leave its bytes intact, not truncate it to zero.
        let pkg = dir.join("pkg");
        std::fs::create_dir_all(&pkg).unwrap();
        write_png(
            &pkg.join("ICON0.PNG"),
            320,
            176,
            image::Rgba([1, 2, 3, 255]),
        );
        let before = std::fs::read(pkg.join("ICON0.PNG")).unwrap();
        let placed = layout(&pkg, &pkg, true).unwrap();
        assert!(placed.is_empty(), "{:?}", placed);
        let after = std::fs::read(pkg.join("ICON0.PNG")).unwrap();
        assert_eq!(before, after, "file bytes changed");
        assert!(!after.is_empty());
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn layout_copies_different_files_with_equal_size_and_mtime() {
        // Two DIFFERENT valid PNGs with the same size and the same mtime
        // are different files: layout --force must copy, not skip.  (The
        // old length+mtime heuristic skipped them and left stale bytes.)
        let dir = tmpdir("layout-equalmeta");
        let src = dir.join("in");
        let pkg = dir.join("pkg");
        std::fs::create_dir_all(&src).unwrap();
        std::fs::create_dir_all(&pkg).unwrap();
        write_png(
            &src.join("ICON0.PNG"),
            320,
            176,
            image::Rgba([1, 2, 3, 255]),
        );
        write_png(
            &pkg.join("ICON0.PNG"),
            320,
            176,
            // The same three byte values in another order: both PNGs encode
            // to the same length, so only the bytes tell them apart.
            image::Rgba([3, 2, 1, 255]),
        );
        // Force both mtimes to the same value.
        // File::set_times (Rust 1.75), not std::fs::set_times, which is newer
        // than the workspace's rust-version (1.88).
        let system = std::time::UNIX_EPOCH + std::time::Duration::from_secs(1_700_000_000);
        let times = std::fs::FileTimes::new().set_modified(system);
        for path in [src.join("ICON0.PNG"), pkg.join("ICON0.PNG")] {
            let file = std::fs::File::options().write(true).open(&path).unwrap();
            file.set_times(times).unwrap();
        }
        // The fixture must keep equal size and mtime, or the test no longer
        // tells a size+mtime shortcut from a byte comparison.
        let (a, b) = (
            std::fs::metadata(src.join("ICON0.PNG")).unwrap(),
            std::fs::metadata(pkg.join("ICON0.PNG")).unwrap(),
        );
        assert_eq!(a.len(), b.len(), "fixture PNGs differ in length");
        assert_eq!(a.modified().unwrap(), b.modified().unwrap(), "fixture mtimes differ");
        let before = std::fs::read(pkg.join("ICON0.PNG")).unwrap();
        let placed = layout(&src, &pkg, true).unwrap();
        assert_eq!(placed.len(), 1, "different file was skipped");
        let after = std::fs::read(pkg.join("ICON0.PNG")).unwrap();
        assert_ne!(before, after, "destination bytes were not replaced");
        std::fs::remove_dir_all(&dir).ok();
    }

    #[cfg(unix)]
    #[test]
    fn layout_hard_link_counts_as_same_file() {
        // A hard link is the same file: layout must skip it, not truncate.
        let dir = tmpdir("layout-hardlink");
        let src = dir.join("in");
        let pkg = dir.join("pkg");
        std::fs::create_dir_all(&src).unwrap();
        std::fs::create_dir_all(&pkg).unwrap();
        write_png(
            &src.join("ICON0.PNG"),
            320,
            176,
            image::Rgba([1, 2, 3, 255]),
        );
        std::fs::hard_link(src.join("ICON0.PNG"), pkg.join("ICON0.PNG")).unwrap();
        let before = std::fs::read(pkg.join("ICON0.PNG")).unwrap();
        let placed = layout(&src, &pkg, true).unwrap();
        assert!(placed.is_empty(), "{:?}", placed);
        let after = std::fs::read(pkg.join("ICON0.PNG")).unwrap();
        assert_eq!(before, after);
        assert!(!after.is_empty());
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn convert_produces_exact_size() {
        let dir = tmpdir("convexact");
        let src = dir.join("src.png");
        write_png(&src, 800, 400, image::Rgba([9, 8, 7, 255]));
        let out = dir.join("out").join("ICON0.PNG");
        convert(&src, "ICON0.PNG", &out, false).unwrap();
        let report = inspect(&out).unwrap();
        assert!(report.ok(), "{:?}", report.problems);
        assert_eq!((report.width, report.height), (320, 176));
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn convert_crops_when_aspect_differs() {
        let dir = tmpdir("convcrop");
        let src = dir.join("src.bmp");
        let img = image::DynamicImage::ImageRgba8(image::RgbaImage::from_pixel(
            100,
            100,
            image::Rgba([1, 1, 1, 255]),
        ));
        img.save_with_format(&src, image::ImageFormat::Bmp).unwrap();
        let out = dir.join("PIC0.PNG");
        convert(&src, "PIC0.PNG", &out, false).unwrap();
        let report = inspect(&out).unwrap();
        assert!(report.ok(), "{:?}", report.problems);
        assert_eq!((report.width, report.height), (1000, 560));
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn convert_rejects_unknown_asset() {
        let dir = tmpdir("convunk");
        let src = dir.join("src.png");
        write_png(&src, 10, 10, image::Rgba([0, 0, 0, 255]));
        let out = dir.join("OUT.PNG");
        assert!(convert(&src, "PIC9.PNG", &out, false).is_err());
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn convert_keeps_rgb_source_rgb() {
        let dir = tmpdir("convrgb");
        let src = dir.join("src.png");
        let img = image::DynamicImage::ImageRgb8(image::RgbImage::from_pixel(
            640,
            352,
            image::Rgb([1, 2, 3]),
        ));
        img.save(&src).unwrap();
        let out = dir.join("ICON0.PNG");
        convert(&src, "ICON0.PNG", &out, false).unwrap();
        let (ct, _bd, alpha) = png_header_info(&out).unwrap();
        assert_eq!(ct, 2, "colour type {} (expected RGB=2)", ct);
        assert!(!alpha);
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn convert_force_alpha_upgrades_rgb() {
        let dir = tmpdir("convforce");
        let src = dir.join("src.png");
        let img = image::DynamicImage::ImageRgb8(image::RgbImage::from_pixel(
            640,
            352,
            image::Rgb([1, 2, 3]),
        ));
        img.save(&src).unwrap();
        let out = dir.join("ICON0.PNG");
        convert(&src, "ICON0.PNG", &out, true).unwrap();
        let (ct, _bd, alpha) = png_header_info(&out).unwrap();
        assert_eq!(ct, 6, "colour type {} (expected RGBA=6)", ct);
        assert!(alpha);
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn layout_refuses_existing_target_without_force() {
        let dir = tmpdir("layoutrefuse");
        let src = dir.join("in");
        std::fs::create_dir_all(&src).unwrap();
        write_png(
            &src.join("ICON0.PNG"),
            320,
            176,
            image::Rgba([0, 0, 0, 255]),
        );
        let pkg = dir.join("pkg");
        std::fs::create_dir_all(&pkg).unwrap();
        std::fs::write(pkg.join("ICON0.PNG"), b"existing").unwrap();
        let err = layout(&src, &pkg, false).unwrap_err();
        assert!(
            format!("{:?}", err).contains("already exists"),
            "err: {:?}",
            err
        );
        // The existing file is untouched.
        assert_eq!(std::fs::read(pkg.join("ICON0.PNG")).unwrap(), b"existing");
        // With force it is replaced.
        let placed = layout(&src, &pkg, true).unwrap();
        assert_eq!(placed.len(), 1);
        assert_ne!(std::fs::read(pkg.join("ICON0.PNG")).unwrap(), b"existing");
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn layout_places_assets_uppercased() {
        let dir = tmpdir("layout");
        let src = dir.join("in");
        std::fs::create_dir_all(&src).unwrap();
        write_png(
            &src.join("icon0.png"),
            320,
            176,
            image::Rgba([0, 0, 0, 255]),
        );
        write_png(
            &src.join("PIC0.PNG"),
            1000,
            560,
            image::Rgba([0, 0, 0, 255]),
        );
        std::fs::write(src.join("note.txt"), b"note").unwrap();
        let usr = dir.join("usrdir");
        let placed = layout(&src, &usr, false).unwrap();
        assert_eq!(placed.len(), 3);
        assert!(usr.join("ICON0.PNG").exists());
        assert!(usr.join("PIC0.PNG").exists());
        assert!(usr.join("NOTE.TXT").exists());
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn png_header_reports_colour_type_and_alpha() {
        let dir = tmpdir("hdr");
        let p = dir.join("ICON0.PNG");
        write_png(&p, 4, 4, image::Rgba([1, 2, 3, 255]));
        let (ct, bd, alpha) = png_header_info(&p).unwrap();
        assert!(ct == 6, "colour type {}", ct);
        assert!(bd == 8, "bit depth {}", bd);
        assert!(alpha);
        std::fs::remove_dir_all(&dir).ok();
    }
}
