//! nids/schema.yaml is the published contract for the library YAML files.
//! Its top level is `additionalProperties: false`, so a key the schema does
//! not declare makes every file that uses it invalid.  These tests check
//! every shipped library file against the top-level property set and the
//! `import_attributes` bounds the schema declares, with controls for an
//! omitted, a valid and invalid values.  (A full JSON Schema validator is
//! not a dependency; this is the part of the schema the stub generator's
//! own fields rely on.)

use serde_yaml::{Mapping, Value};
use std::path::{Path, PathBuf};

fn nids() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("nids")
}

fn schema() -> Mapping {
    let text = std::fs::read_to_string(nids().join("schema.yaml")).unwrap();
    serde_yaml::from_str::<Value>(&text)
        .unwrap()
        .as_mapping()
        .unwrap()
        .clone()
}

fn key(s: &str) -> Value {
    Value::String(s.to_string())
}

/// The top-level rules this gate enforces: no undeclared key, and
/// `import_attributes`, when present, an integer within the schema's bounds.
fn violations(schema: &Mapping, doc: &Value) -> Vec<String> {
    let props = schema
        .get(key("properties"))
        .and_then(Value::as_mapping)
        .expect("schema has properties");
    assert_eq!(
        schema.get(key("additionalProperties")),
        Some(&Value::Bool(false)),
        "the gate assumes a closed top level"
    );
    let mut out = Vec::new();
    let doc = match doc.as_mapping() {
        Some(m) => m,
        None => return vec!["document is not a mapping".into()],
    };
    for k in doc.keys() {
        if !props.contains_key(k) {
            out.push(format!("undeclared key {k:?}"));
        }
    }
    if let Some(v) = doc.get(key("import_attributes")) {
        let rule = props
            .get(key("import_attributes"))
            .and_then(Value::as_mapping)
            .expect("schema declares import_attributes");
        assert_eq!(rule.get(key("type")), Some(&key("integer")));
        let min = rule.get(key("minimum")).and_then(Value::as_i64).unwrap();
        let max = rule.get(key("maximum")).and_then(Value::as_i64).unwrap();
        match v.as_i64() {
            Some(n) if n >= min && n <= max => {}
            Some(n) => out.push(format!("import_attributes {n} outside {min}..={max}")),
            None => out.push(format!("import_attributes {v:?} is not an integer")),
        }
    }
    out
}

#[test]
fn schema_declares_import_attributes_as_a_u16_defaulting_to_9() {
    let s = schema();
    let rule = s
        .get(key("properties"))
        .and_then(Value::as_mapping)
        .and_then(|p| p.get(key("import_attributes")))
        .and_then(Value::as_mapping)
        .expect("import_attributes is declared");
    assert_eq!(rule.get(key("minimum")).and_then(Value::as_i64), Some(0));
    assert_eq!(rule.get(key("maximum")).and_then(Value::as_i64), Some(65535));
    assert_eq!(rule.get(key("default")).and_then(Value::as_i64), Some(9));
    assert_eq!(
        rule.get(key("default")).and_then(Value::as_i64),
        Some(nidgen::stubgen::DEFAULT_IMPORT_ATTRIBUTES as i64),
        "schema default and generator default agree"
    );
}

#[test]
fn every_shipped_library_file_passes_the_top_level_gate() {
    let s = schema();
    let mut checked = 0;
    // Library files: nids/extracted/*.yaml and the top-level seed files
    // (schema.yaml and aliases.yaml are not library files).
    for d in [nids().join("extracted"), nids()] {
        for entry in std::fs::read_dir(&d).unwrap() {
            let path = entry.unwrap().path();
            if path.extension().and_then(|e| e.to_str()) != Some("yaml") {
                continue;
            }
            let name = path.file_name().unwrap().to_string_lossy();
            if name == "schema.yaml" || name == "aliases.yaml" {
                continue;
            }
            let doc: Value =
                serde_yaml::from_str(&std::fs::read_to_string(&path).unwrap()).unwrap();
            let v = violations(&s, &doc);
            assert!(v.is_empty(), "{}: {v:?}", path.display());
            checked += 1;
        }
    }
    assert!(checked > 50, "only {checked} library files checked");
}

#[test]
fn import_attributes_controls() {
    let s = schema();
    let base = "library: sys_x\nmodule: sys_x\nexports: []\n";
    let doc = |extra: &str| -> Value { serde_yaml::from_str(&format!("{base}{extra}")).unwrap() };
    // Omitted, and valid values (the hex spelling the shipped files use).
    assert!(violations(&s, &doc("")).is_empty());
    assert!(violations(&s, &doc("import_attributes: 0x0001\n")).is_empty());
    assert!(violations(&s, &doc("import_attributes: 65535\n")).is_empty());
    // Invalid: out of range, negative, not an integer, and an undeclared key.
    assert!(!violations(&s, &doc("import_attributes: 65536\n")).is_empty());
    assert!(!violations(&s, &doc("import_attributes: -1\n")).is_empty());
    assert!(!violations(&s, &doc("import_attributes: \"1\"\n")).is_empty());
    assert!(!violations(&s, &doc("import_attribute: 1\n")).is_empty());
}
