//! Integration test: load the screenshot YAML and assert the rendered stub
//! archive source contains every the platform ABI-compatible section + per-export quartet.
//!
//! This test does NOT invoke the PPU toolchain (avoids needing $PS3DEV on CI);
//! the assembled-archive sanity check happens in scripts/build-cell-stub-archives.sh
//! and the verification gate in samples/hello-ppu-screenshot/.

use std::path::PathBuf;

use nidgen::{db, stubgen, AbiMode};

fn yaml_path() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("nids")
        .join("extracted")
        .join("libsysutil_screenshot_stub.yaml")
}

#[test]
fn screenshot_yaml_renders_complete_cell_sdk_stub() {
    let lib = db::load_library(&yaml_path()).expect("yaml loads");

    assert_eq!(lib.library, "cellScreenShotUtility");
    assert_eq!(lib.archive_name.as_deref(), Some("sysutil_screenshot"));
    assert_eq!(lib.exports.len(), 4);

    let asm = stubgen::render_library(&lib, AbiMode::Ilp32);

    // Six required sections.
    for section in [
        ".data.sceFStub.cellScreenShotUtility",
        ".rodata.sceResident",
        ".lib.import.cellScreenShotUtility",
        ".rodata.sceFNID",
        ".sceStub.text",
        ".opd",
    ] {
        assert!(asm.contains(section), "missing section: {section}");
    }

    // Library name in sceResident.
    assert!(asm.contains("\"cellScreenShotUtility\""));
    // Per-library fnid anchor.
    assert!(asm.contains("__nidgen_cellScreenShotUtility_fnid_anchor"));

    // Each export must contribute the full quartet: stub, fnid, trampoline, opd.
    let nids: [(&str, &str); 4] = [
        ("cellScreenShotEnable", "0x9e33ab8f"),
        ("cellScreenShotDisable", "0xfc6f4e74"),
        ("cellScreenShotSetParameter", "0xd3ad63e4"),
        ("cellScreenShotSetOverlayImage", "0x7a9c2243"),
    ];
    for (name, nid) in nids {
        assert!(
            asm.contains(&format!("{name}_stub:")),
            "missing slot: {name}"
        );
        assert!(
            asm.contains(&format!("{name}_fnid:")),
            "missing fnid: {name}"
        );
        assert!(
            asm.contains(&format!("__{name}:")),
            "missing trampoline: {name}"
        );
        assert!(
            asm.contains(&format!(".long __{name}, .TOC.")),
            "missing opd entry EA+TOC: {name}",
        );
        assert!(asm.contains(nid), "missing nid value {nid} for {name}");
    }

    // Trampoline body must be the frame-less ILP32 tail-call form: save
    // the caller TOC word with stw at sp+40 and bctr (sprx-linker restores
    // r2 with lwz at the call site), with no LR save and no stwu/stdu of SP.
    assert!(
        asm.contains("__cellScreenShotEnable:\n\tstw    2,40(1)\n"),
        "trampoline must start by saving caller TOC word at sp+40"
    );
    assert!(
        !asm.contains("\tstd "),
        "ILP32 trampoline must not use an 8-byte std"
    );
    assert!(asm.contains("bctr"), "trampoline must tail-call with bctr");
    assert!(
        !asm.contains("bctrl"),
        "trampoline must not use wrapping bctrl"
    );
    assert!(!asm.contains("mflr"), "trampoline must not save LR");
    assert!(
        !asm.contains("stdu") && !asm.contains("stwu"),
        "trampoline must not allocate a frame"
    );
    assert!(
        asm.contains("cellScreenShotEnable_stub@ha"),
        "trampoline missing stub-slot load",
    );

    // Import attributes precede the function count in the 44-byte header.
    let header = asm
        .split_once("__nidgen_cellScreenShotUtility_header:\n")
        .unwrap()
        .1;
    let fields: Vec<_> = header
        .lines()
        .take(3)
        .map(|line| line.split('#').next().unwrap().trim())
        .collect();
    assert!(
        fields == [".4byte 0x2c000001", ".2byte 0x0009", ".2byte 4"],
        "expected size/version, import attributes, then four function imports: {fields:?}",
    );
}

#[test]
fn screenshot_yaml_lp64_keeps_compact_fstub_stride() {
    let lib = db::load_library(&yaml_path()).expect("yaml loads");
    let asm = stubgen::render_library(&lib, AbiMode::Lp64);

    assert!(
        asm.contains(".size cellScreenShotEnable_stub, 4"),
        "LP64 fstub slot must stay 4 bytes"
    );
    assert!(
        asm.contains("cellScreenShotEnable_stub:\n\t.4byte __cellScreenShotEnable"),
        "LP64 fstub slot must be a 32-bit compact descriptor pointer"
    );
    assert!(
        !asm.contains(".8byte __cellScreenShotEnable"),
        "LP64 fstub slot must not be widened to 8 bytes"
    );
    assert!(
        asm.contains("lwz    12,cellScreenShotEnable_stub@l(12)")
            || asm.contains("lwz 12,cellScreenShotEnable_stub@l(12)"),
        "LP64 trampoline must load the 4-byte fstub slot"
    );
    assert!(
        !asm.contains("ld     12,cellScreenShotEnable_stub@l(12)")
            && !asm.contains("ld 12,cellScreenShotEnable_stub@l(12)"),
        "LP64 trampoline must not use an 8-byte fstub load"
    );
    assert!(
        asm.contains("std    2,40(1)") || asm.contains("std 2,40(1)"),
        "LP64 trampoline must preserve caller TOC at sp+40"
    );
    assert!(asm.contains("bctr"), "LP64 trampoline must tail-call");
    assert!(
        !asm.contains("bctrl"),
        "LP64 trampoline must not use wrapping bctrl"
    );
}
