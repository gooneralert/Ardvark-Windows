// @limnixz
fn main() {
    #[cfg(target_os = "macos")]
    {
        cc::Build::new()
            .file("src/rbx_window.m")
            .flag("-fobjc-arc")
            .flag("-mmacosx-version-min=11.0")
            .compile("rbx_window");
        println!("cargo:rustc-link-lib=framework=Cocoa");
        println!("cargo:rustc-link-lib=framework=CoreGraphics");
        println!("cargo:rustc-link-lib=framework=ApplicationServices");
        println!("cargo:rustc-link-lib=framework=WebKit");
        println!("cargo:rerun-if-changed=src/rbx_window.m");
    }
    #[cfg(target_os = "windows")]
    {
        cc::Build::new().file("src/rbx_window.c").compile("rbx_window");
        for library in ["user32", "winmm", "gdi32"] {
            println!("cargo:rustc-link-lib={library}");
        }
        println!("cargo:rerun-if-changed=src/rbx_window.c");
    }
    println!("cargo:rerun-if-changed=../src/themes");
    tauri_build::build()
}
