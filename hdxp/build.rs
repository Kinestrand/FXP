use std::path::PathBuf;
use std::process::Command;

fn find_rc_exe() -> PathBuf {
    if let Ok(out) = Command::new("where.exe").arg("rc.exe").output() {
        if out.status.success() {
            if let Some(line) = String::from_utf8_lossy(&out.stdout).lines().next() {
                let p = PathBuf::from(line.trim());
                if p.exists() {
                    return p;
                }
            }
        }
    }
    let mut sdk_roots = Vec::new();
    if let Some(dir) = std::env::var_os("WindowsSdkDir") {
        sdk_roots.push(PathBuf::from(dir).join("bin"));
    }
    sdk_roots.push(PathBuf::from(r"C:\Program Files (x86)\Windows Kits\10\bin"));
    let mut candidates: Vec<PathBuf> = Vec::new();
    for kits in sdk_roots {
        if let Ok(entries) = std::fs::read_dir(&kits) {
            for e in entries.flatten() {
                let p = e.path().join("x64").join("rc.exe");
                if p.exists() {
                    candidates.push(p);
                }
            }
        }
    }
    candidates.sort();
    candidates.pop().expect(
        "Could not locate Windows SDK rc.exe. Install Visual Studio 2022 (or Build Tools) with the Desktop development with C++ workload and Windows 10/11 SDK."
    )
}

fn main() {
    println!("cargo:rerun-if-changed=hdxp.rc");
    println!("cargo:rerun-if-changed=assets/hdxp.ico");

    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() != Ok("windows") {
        return;
    }

    let out_dir = PathBuf::from(std::env::var("OUT_DIR").expect("OUT_DIR not set"));
    let res_path = out_dir.join("hdxp.res");
    let rc = find_rc_exe();
    let status = Command::new(&rc)
        .arg("/nologo")
        .arg("/fo")
        .arg(&res_path)
        .arg("hdxp.rc")
        .output()
        .expect("Failed to run rc.exe");
    if !status.status.success() {
        panic!(
            "rc.exe failed ({}): {}",
            status.status,
            String::from_utf8_lossy(&status.stderr)
        );
    }
    println!("cargo:rustc-link-arg-bin=hdxp={}", res_path.display());
}
