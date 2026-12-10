//! End-to-end tests over generated fixtures: the real binary, real files,
//! including the negative cases (wrong size, wrong format, missing alpha).

use std::path::{Path, PathBuf};
use std::process::Command;

use image::GenericImageView;

fn bin() -> &'static str {
    env!("CARGO_BIN_EXE_xmb-media")
}

fn tmpdir(tag: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!("xmb-media-it-{}-{}", tag, std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    dir
}

fn write_png(path: &Path, w: u32, h: u32) {
    let img = image::DynamicImage::ImageRgba8(image::RgbaImage::from_pixel(
        w,
        h,
        image::Rgba([10, 20, 30, 255]),
    ));
    img.save_with_format(path, image::ImageFormat::Png).unwrap();
}

fn write_rgb_png(path: &Path, w: u32, h: u32) {
    let img =
        image::DynamicImage::ImageRgb8(image::RgbImage::from_pixel(w, h, image::Rgb([10, 20, 30])));
    img.save_with_format(path, image::ImageFormat::Png).unwrap();
}

fn run(args: &[&str]) -> (bool, String, String) {
    let out = Command::new(bin()).args(args).output().unwrap();
    (
        out.status.success(),
        String::from_utf8_lossy(&out.stdout).into_owned(),
        String::from_utf8_lossy(&out.stderr).into_owned(),
    )
}

#[test]
fn check_passes_on_conforming_set() {
    let dir = tmpdir("check-ok");
    write_png(&dir.join("ICON0.PNG"), 320, 176);
    write_png(&dir.join("PIC0.PNG"), 1000, 560);
    write_png(&dir.join("PIC1.PNG"), 1920, 1080);
    write_png(&dir.join("PIC2.PNG"), 310, 250);
    let (ok, stdout, _) = run(&["check", dir.to_str().unwrap()]);
    assert!(ok, "stdout: {}", stdout);
    assert!(stdout.contains("ICON0.PNG: OK"));
    assert!(stdout.contains("PIC2.PNG: OK"));
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn check_fails_on_wrong_size() {
    let dir = tmpdir("check-bad-size");
    write_png(&dir.join("ICON0.PNG"), 321, 176);
    let (ok, stdout, _) = run(&["check", dir.to_str().unwrap()]);
    assert!(!ok);
    assert!(stdout.contains("321x176"));
    assert!(stdout.contains("expected 320x176"));
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn check_fails_on_wrong_format() {
    let dir = tmpdir("check-bad-format");
    let p = dir.join("ICON0.PNG");
    let img = image::DynamicImage::ImageRgba8(image::RgbaImage::from_pixel(
        320,
        176,
        image::Rgba([1, 2, 3, 255]),
    ));
    img.save_with_format(&p, image::ImageFormat::Bmp).unwrap();
    let (ok, stdout, _) = run(&["check", dir.to_str().unwrap()]);
    assert!(!ok);
    assert!(stdout.contains("not PNG"));
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn check_reports_alpha_presence() {
    let dir = tmpdir("check-alpha");
    write_png(&dir.join("ICON0.PNG"), 320, 176);
    write_rgb_png(&dir.join("PIC1.PNG"), 1920, 1080);
    let (ok, stdout, _) = run(&["check", dir.to_str().unwrap()]);
    assert!(ok, "stdout: {}", stdout);
    assert!(stdout.contains("alpha=true"));
    assert!(stdout.contains("alpha=false"));
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn check_explicit_files() {
    let dir = tmpdir("check-files");
    let icon = dir.join("ICON0.PNG");
    write_png(&icon, 320, 176);
    let (ok, stdout, _) = run(&["check", icon.to_str().unwrap()]);
    assert!(ok, "stdout: {}", stdout);
    assert!(stdout.contains("ICON0.PNG: OK"));
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn check_unknown_name_in_file_list_fails() {
    let dir = tmpdir("check-unknown");
    let p = dir.join("PIC9.PNG");
    write_png(&p, 10, 10);
    let (ok, _, stderr) = run(&["check", p.to_str().unwrap()]);
    assert!(!ok);
    assert!(stderr.contains("not an XMB image asset"));
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn convert_jpeg_to_icon0() {
    let dir = tmpdir("convert-jpeg");
    let src = dir.join("src.jpg");
    let img = image::DynamicImage::ImageRgb8(image::RgbImage::from_pixel(
        640,
        352,
        image::Rgb([1, 2, 3]),
    ));
    img.save_with_format(&src, image::ImageFormat::Jpeg)
        .unwrap();
    let out = dir.join("out").join("ICON0.PNG");
    let (ok, stdout, _) = run(&[
        "convert",
        src.to_str().unwrap(),
        "--as",
        "ICON0.PNG",
        "-o",
        out.to_str().unwrap(),
    ]);
    assert!(ok, "stdout: {}", stdout);
    let (ok2, stdout2, _) = run(&["check", out.to_str().unwrap()]);
    assert!(ok2, "stdout2: {}", stdout2);
    assert!(stdout2.contains("320x176") || stdout2.contains("OK"));
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn convert_all_four_assets_exact() {
    let dir = tmpdir("convert-all");
    let src = dir.join("src.bmp");
    let img = image::DynamicImage::ImageRgba8(image::RgbaImage::from_pixel(
        100,
        100,
        image::Rgba([7, 7, 7, 255]),
    ));
    img.save_with_format(&src, image::ImageFormat::Bmp).unwrap();
    for (name, w, h) in xmb_media::ASSETS {
        let name_stripped = name.strip_suffix(".PNG").unwrap_or(name);
        let out = dir.join(name);
        let (ok, stdout, stderr) = run(&[
            "convert",
            src.to_str().unwrap(),
            "--as",
            name_stripped,
            "-o",
            out.to_str().unwrap(),
        ]);
        assert!(ok, "convert {}: stdout={} stderr={}", name, stdout, stderr);
        let (ok2, stdout2, stderr2) = run(&["check", out.to_str().unwrap()]);
        assert!(ok2, "check {}: stdout={} stderr={}", name, stdout2, stderr2);
        let meta = image::ImageReader::open(&out).unwrap().decode().unwrap();
        assert_eq!(meta.dimensions(), (w, h), "{}", name);
    }
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn convert_rejects_unknown_asset_name() {
    let dir = tmpdir("convert-unknown");
    let src = dir.join("src.png");
    write_png(&src, 10, 10);
    let out = dir.join("OUT.PNG");
    let (ok, _, stderr) = run(&[
        "convert",
        src.to_str().unwrap(),
        "--as",
        "PIC9.PNG",
        "-o",
        out.to_str().unwrap(),
    ]);
    assert!(!ok);
    assert!(stderr.contains("unknown asset"));
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn layout_places_next_to_param_sfo() {
    let dir = tmpdir("layout");
    let src = dir.join("in");
    std::fs::create_dir_all(&src).unwrap();
    write_png(&src.join("ICON0.PNG"), 320, 176);
    write_png(&src.join("pic1.png"), 1920, 1080);
    let usr = dir.join("pkg").join("USRDIR");
    let (ok, stdout, _) = run(&[
        "layout",
        src.to_str().unwrap(),
        "--usrdir",
        usr.to_str().unwrap(),
    ]);
    assert!(ok, "stdout: {}", stdout);
    assert!(usr.join("ICON0.PNG").exists());
    assert!(usr.join("PIC1.PNG").exists());
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn check_missing_directory_fails() {
    let (ok, _, stderr) = run(&["check", "/nonexistent/path/xyz123"]);
    assert!(!ok);
    assert!(stderr.contains("error"));
}
