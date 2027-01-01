# SPDX-License-Identifier: GPL-3.0-or-later
import glob, hashlib, os, re, shutil, subprocess, sys, urllib.request, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "build", "xlipse")
STAGE = os.path.join(ROOT, "build", "apk")
UPSTREAM_VERSION = "v0.15.2"
UPSTREAM_URL = "https://github.com/tiann/iDroid/releases/download/%s/iDroid-%s.apk" % (UPSTREAM_VERSION, UPSTREAM_VERSION)
UPSTREAM = os.path.join(ROOT, "build", "upstream", "iDroid-%s.apk" % UPSTREAM_VERSION)
UPSTREAM_SHA256 = "3d123f3dabefcaa2dd514305bf894dc46200836b91f527258bb9d42c387570ff"
RVG = os.path.join(ROOT, "work", "src", "reims-vgpu")
ADRENOTOOLS = os.path.join(ROOT, "work", "src", "libadrenotools")
RADV = os.path.join(ROOT, "build", "radv")
M2V = os.path.join(ROOT, "work", "src", "metal2vulkan")
VERSION_NAME = os.environ.get("VERSION_NAME", "0.15-xlipse49")
VERSION_CODE = os.environ.get("VERSION_CODE", "610")
RUST_TARGET = "aarch64-linux-android"
OWN_ASSETS = {"assets/LICENSE", "assets/revision.txt"}
NOT_CARRIED = re.compile(r"lib(vulkan_\w+|idroid_vulkan|gsl_alloc_hook|hook_impl|main_hook|file_redirect_hook)\.so$")
EXE = ".exe" if os.name == "nt" else ""


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd)[:200])
    subprocess.run(cmd, check=True, **kw)


def sdk():
    for d in [os.environ.get("ANDROID_HOME"), os.environ.get("ANDROID_SDK_ROOT"),
              os.path.join(os.environ.get("LOCALAPPDATA", ""), "Android", "Sdk"),
              os.path.expanduser("~/Android/Sdk"), os.path.expanduser("~/Library/Android/sdk")]:
        if d and os.path.isdir(os.path.join(d, "build-tools")):
            return d
    sys.exit("build-xlipse: no Android SDK (set ANDROID_HOME)")


def gpu_sources():
    for name, d in (("reims-vgpu", RVG), ("metal2vulkan", M2V)):
        git = lambda *a: subprocess.run(["git", "-C", d] + list(a), capture_output=True, text=True)
        head, applied = git("rev-parse", "HEAD").stdout.strip(), git("rev-parse", "-q", "--verify", "refs/idroid/applied").stdout.strip()
        if not head or head != applied or git("status", "--porcelain").stdout.strip():
            sys.exit("build-xlipse: work/src/%s is not gpu/patches/%s as saved (scripts/gpu-sources.sh)" % (name, name))


def gpu_libraries(llvm, lib):
    gpu_sources()
    prebuilt = os.environ.get("XLIPSE_PREBUILT_GPU")
    if prebuilt:
        for f in ("libreims_vgpu.so", "libreims_vgpu_compile.so"):
            shutil.copy(os.path.join(prebuilt, f), os.path.join(lib, f))
        return
    cargo = shutil.which("cargo") or os.path.join(os.path.expanduser("~"), ".cargo", "bin", "cargo" + EXE)
    wrapper = lambda n: os.path.join(llvm, n + (".cmd" if os.name == "nt" else ""))
    env = dict(os.environ,
               CARGO_TARGET_DIR=os.environ.get("CARGO_TARGET_DIR") or os.path.join(RVG, "target"),
               CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER=wrapper("aarch64-linux-android33-clang"),
               CC_aarch64_linux_android=wrapper("aarch64-linux-android33-clang"),
               CXX_aarch64_linux_android=wrapper("aarch64-linux-android33-clang++"),
               AR_aarch64_linux_android=os.path.join(llvm, "llvm-ar" + EXE),
               CARGO_TARGET_AARCH64_LINUX_ANDROID_RUSTFLAGS="-C link-arg=-Wl,-z,max-page-size=16384 "
               "-C link-arg=-Wl,--pack-dyn-relocs=relr -C link-arg=-Wl,--use-android-relr-tags")
    run([cargo, "rustc", "--release", "--target", RUST_TARGET, "-p", "reims-vgpu-c", "--lib", "--crate-type", "cdylib",
         "--no-default-features", "--", "-C", "link-arg=-Wl,-soname,libreims_vgpu.so"], cwd=RVG, env=env)
    run([cargo, "build", "--release", "--target", RUST_TARGET, "-p", "reims-vgpu",
         "--no-default-features", "--bin", "reims-vgpu-compile"], cwd=RVG, env=env)
    built = os.path.join(env["CARGO_TARGET_DIR"], RUST_TARGET, "release")
    strip = os.path.join(llvm, "llvm-strip" + EXE)
    run([strip, "-o", os.path.join(lib, "libreims_vgpu.so"), os.path.join(built, "libreims_vgpu_c.so")])
    run([strip, "-o", os.path.join(lib, "libreims_vgpu_compile.so"), os.path.join(built, "reims-vgpu-compile")])


def radv(llvm, lib):
    driver, notice = os.path.join(RADV, "libvulkan_radeon.so"), os.path.join(RADV, "NOTICE.txt")
    if not os.path.exists(driver):
        print("build-xlipse: no build/radv: the package carries Samsung's driver alone")
        return ""
    wrapper = lambda n: os.path.join(llvm, n + (".cmd" if os.name == "nt" else ""))
    c, cxx = wrapper("aarch64-linux-android29-clang"), wrapper("aarch64-linux-android29-clang++")
    o = os.path.join(OUT, "obj", "radv")
    os.makedirs(o, exist_ok=True)
    src = lambda *p: os.path.join(ADRENOTOOLS, *p)
    host = lambda n: os.path.join(ROOT, "gpu", "host", n)
    inc = ["-I", src("include"), "-I", src(), "-I", src("lib", "linkernsbypass")]
    shared = ["-shared", "-s", "-fvisibility=hidden", "-Wl,-z,max-page-size=16384"]
    bypass = [src("lib", "linkernsbypass", n) for n in ("android_linker_ns.cpp", "elf_soname_patcher.cpp")]
    flags = ["-O2", "-fPIC", "-static-libstdc++"]
    impl = os.path.join(lib, "libhook_impl.so")
    run([cxx, *flags, *shared, *inc, "-Wl,-soname,libhook_impl.so", "-o", impl, src("src", "hook", "hook_impl.cpp"),
         *bypass, "-landroid", "-ldl", "-llog"])
    for hook in ("main_hook", "file_redirect_hook", "gsl_alloc_hook"):
        run([c, "-O2", "-fPIC", *shared, *inc, "-Wl,-z,global", "-Wl,-soname,lib%s.so" % hook,
             "-o", os.path.join(lib, "lib%s.so" % hook), src("src", "hook", hook + ".c"), impl])
    objects = []
    for n in ("vulkan_shim.c", "vulkan_adapt.c"):
        objects.append(os.path.join(o, n + ".o"))
        run([c, "-std=gnu11", "-O2", "-fPIC", *inc, "-c", host(n), "-o", objects[-1]])
    run([cxx, *flags, *shared, *inc, "-Wl,-soname,libvulkan.so.1", "-Wl,--version-script," + host("vulkan_shim.map"),
         "-o", os.path.join(lib, "libidroid_vulkan.so"), *objects, src("src", "driver.cpp"), src("src", "bcenabler.cpp"),
         *bypass, "-landroid", "-ldl", "-llog"])
    shutil.copy(driver, lib)
    return "\n== RADV for Xclipse ==\n\n" + open(notice, encoding="utf-8").read() + \
        "\n== libadrenotools ==\n\n" + open(src("LICENSE"), encoding="utf-8").read()


def version_key(name):
    return [int(x) if x.isdigit() else x for x in re.split(r"[.-]", name)]


def main():
    S = sdk()
    ndk = os.environ.get("ANDROID_NDK") or os.path.join(S, "ndk", sorted(os.listdir(os.path.join(S, "ndk")), key=version_key)[-1])
    llvm = glob.glob(os.path.join(ndk, "toolchains", "llvm", "prebuilt", "*", "bin"))[0]
    clang, clangxx = os.path.join(llvm, "clang" + EXE), os.path.join(llvm, "clang++" + EXE)
    page = ["-Wl,-z,max-page-size=16384"]
    strip = os.path.join(llvm, "llvm-strip" + EXE)

    shutil.rmtree(OUT, ignore_errors=True)
    shutil.rmtree(STAGE, ignore_errors=True)
    lib = os.path.join(STAGE, "lib", "arm64-v8a")
    for d in (os.path.join(OUT, "obj"), lib, os.path.join(STAGE, "assets")):
        os.makedirs(d, exist_ok=True)
    with open(os.path.join(STAGE, "version.properties"), "w", newline="\n") as v:
        v.write("name=%s\ncode=%s\n" % (VERSION_NAME, VERSION_CODE))

    if not os.path.exists(UPSTREAM):
        os.makedirs(os.path.dirname(UPSTREAM), exist_ok=True)
        print("downloading", UPSTREAM_URL)
        urllib.request.urlretrieve(UPSTREAM_URL, UPSTREAM + ".part")
        os.replace(UPSTREAM + ".part", UPSTREAM)
    digest = hashlib.sha256(open(UPSTREAM, "rb").read()).hexdigest()
    if digest != UPSTREAM_SHA256:
        sys.exit("build-xlipse: %s is not the %s release (sha256 %s)" % (UPSTREAM, UPSTREAM_VERSION, digest))

    cm = open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8").read()
    srcs = re.search(r"add_executable\(ikernel\s+(.*?)\)", cm, re.S).group(1).split()
    flags = ["--target=aarch64-linux-android33", "-O2", "-g", "-DNDEBUG", "-Wall", "-Wextra",
             "-Wno-unused-parameter", "-fno-exceptions", "-fno-rtti", "-fno-stack-protector",
             "-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=0", "-I" + os.path.join(ROOT, "kernel")]
    procs, objs = [], []
    for s in srcs:
        o = os.path.join(OUT, "obj", os.path.basename(s) + ".o")
        objs.append(o)
        extra = [] if s.endswith(".S") else ["-std=c++20"]
        procs.append((s, subprocess.Popen([clangxx] + flags + extra + ["-c", os.path.join(ROOT, s), "-o", o])))
    bad = [s for s, p in procs if p.wait() != 0]
    if bad:
        sys.exit("build-xlipse: ikernel did not compile: " + ", ".join(bad))
    kernel = os.path.join(OUT, "obj", "ikernel")
    run([clangxx, "--target=aarch64-linux-android33", "-static"] + page + ["-o", kernel] + objs)
    run([strip, "--strip-debug", "-o", os.path.join(lib, "libikernel.so"), kernel])

    fix = []
    hdr = glob.glob(os.path.join(llvm, "..", "sysroot", "usr", "include", "android", "surface_control.h"))[0]
    text = open(hdr, encoding="utf-8").read()
    fixed = text.replace("const ARect&", "const ARect*")
    fixed = re.sub(r"(typedef void \(\*ASurfaceTransaction_OnCommit\)\([^;]*?\))\s*__INTRODUCED_IN\(31\);", r"\1;", fixed)
    if "ASurfaceTransaction_OnBufferRelease" not in fixed:
        end = fixed.rindex("__END_DECLS")
        fixed = fixed[:end] + ("typedef void (*ASurfaceTransaction_OnBufferRelease)(void* _Null_unspecified context,"
                               " int release_fence_fd);\n\n") + fixed[end:]
    if fixed != text:
        d = os.path.join(OUT, "ndkfix", "android")
        os.makedirs(d, exist_ok=True)
        open(os.path.join(d, "surface_control.h"), "w", encoding="utf-8").write(fixed)
        fix = ["-I" + os.path.join(OUT, "ndkfix")]
    run([clang, "--target=aarch64-linux-android29", "-O2", "-Wall", "-Wextra", "-shared", "-fPIC"] + page + fix + [
         "-o", os.path.join(lib, "libidroidpanel.so"), os.path.join(ROOT, "app", "jni", "display.c"),
         os.path.join(ROOT, "app", "jni", "video.c"),
         "-landroid", "-lnativewindow", "-llog", "-ldl"])
    run([clang, "--target=aarch64-linux-android29", "-O2", "-Wall", "-Wextra", "-fPIE", "-pie"] + page + [
         "-o", os.path.join(lib, "libidroidrelay.so"), os.path.join(ROOT, "tools", "display-relay.c")])
    run([clang, "--target=aarch64-linux-android29", "-O2", "-Wall", "-Wextra", "-fPIE", "-pie"] + page + [
         "-o", os.path.join(lib, "libidroidkeygrab.so"), os.path.join(ROOT, "app", "jni", "keygrab.c")])
    run([clangxx, "--target=aarch64-linux-android29", "-std=c++17", "-O3", "-Wall", "-Wextra", "-shared", "-fPIC",
         "-static-libstdc++"] + page + ["-o", os.path.join(lib, "libidroidavc.so"),
         os.path.join(ROOT, "app", "jni", "avc_service.cpp"), os.path.join(ROOT, "app", "hw_avc.cpp"),
         "-landroid", "-lmediandk", "-llog"])
    run([clang, "--target=aarch64-linux-android29", "-O2", "-Wall", "-Wextra", "-shared", "-fPIC"] + page + [
         "-o", os.path.join(lib, "libidroidvoice.so"), os.path.join(ROOT, "app", "jni", "usb_voice.c")])

    env = dict(os.environ, CGO_ENABLED="1", GOOS="android", GOARCH="arm64")
    wrapper = os.path.join(llvm, "aarch64-linux-android29-clang" + (".cmd" if os.name == "nt" else ""))
    env["CC"] = wrapper if os.path.exists(wrapper) else clang + " --target=aarch64-linux-android29"
    fwdir = os.path.join(ROOT, "tools", "fwprep")
    moddir = subprocess.run(["go", "list", "-m", "-f", "{{.Dir}}", "github.com/blacktop/go-apfs"],
                            cwd=fwdir, capture_output=True, text=True, check=True).stdout.strip()
    def _rmtree(path):
        def _onerror(fn, p, exc):
            os.chmod(p, 0o755)
            fn(p)
        shutil.rmtree(path, onerror=_onerror)

    apfs_dir = os.path.join(OUT, "apfs")
    if os.path.isdir(apfs_dir):
        _rmtree(apfs_dir)
    shutil.copytree(moddir, apfs_dir)
    for root, dirs, files in os.walk(apfs_dir):
        for name in files:
            os.chmod(os.path.join(root, name), 0o644)
    patch_bin = shutil.which("patch") or r"C:\Program Files\Git\usr\bin\patch.exe"
    for patch in ("go-apfs.patch", "go-apfs-owner.patch", "go-apfs-meta.patch"):
        patch_path = os.path.join(fwdir, patch)
        if os.path.isfile(patch_path):
            subprocess.run([patch_bin, "-s", "-f", "-F", "0", "-d", apfs_dir, "-p1", "-i", patch_path], check=True)
    fwsrc = os.path.join(OUT, "fwprep-src")
    if os.path.isdir(fwsrc):
        _rmtree(fwsrc)
    os.makedirs(fwsrc)
    for name in os.listdir(fwdir):
        if name.endswith(".go") or name in ("go.mod", "go.sum"):
            shutil.copy2(os.path.join(fwdir, name), os.path.join(fwsrc, name))
    for package in ("aea", "lzraven"):
        shutil.copytree(os.path.join(fwdir, package), os.path.join(fwsrc, package))
    run(["go", "mod", "edit", "-replace=github.com/blacktop/go-apfs=../apfs"], cwd=fwsrc, env=env)
    run(["go", "build", "-trimpath", "-ldflags=-s -w -extldflags=" + page[0], "-o", os.path.join(lib, "libfwprep.so"), "."],
        cwd=fwsrc, env=env)

    wire = re.search(r"^#define RGFX_VERSION (\d+)$", open(os.path.join(
        RVG, "crates", "reims-vgpu-graphics", "include", "reims_graphics_wire.h"), encoding="utf-8").read(), re.M)
    with zipfile.ZipFile(UPSTREAM) as up:
        for bundle in ("gpu/reims-graphics.bundle/", "gpu-watch/reims-graphics.bundle/",
                       "gpu-mac/reims-graphics.bundle/Contents/Resources/"):
            if "assets/%swire-version-%s" % (bundle, wire.group(1)) not in up.namelist():
                sys.exit("build-xlipse: work/src/reims-vgpu's wire %s is not the %s's" % (wire.group(1), bundle))
    gpu_libraries(llvm, lib)
    notices = radv(llvm, lib)
    host = os.path.join(OUT, "obj", "gpu-host")
    run([clangxx, "--target=aarch64-linux-android33", "-std=c++17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
         "-Wno-unused-parameter", "-I" + os.path.join(RVG, "crates", "reims-vgpu-c", "include"),
         "-I" + os.path.join(RVG, "crates", "reims-vgpu-graphics", "include"),
         "-I" + os.path.join(RVG, "guest", "kext", "src"), "-I" + os.path.join(ROOT, "kernel"),
         os.path.join(ROOT, "gpu", "host", "gpu-host.cpp"), "-o", host, "-L" + lib, "-lreims_vgpu",
         "-lmediandk", "-lnativewindow", "-landroid", "-static-libstdc++", "-Wl,-rpath,$ORIGIN/../lib:$ORIGIN"] + page)
    run([strip, "-o", os.path.join(lib, "libgpuhost.so"), host])

    taken = []
    with zipfile.ZipFile(UPSTREAM) as up:
        for i in up.infolist():
            if i.is_dir() or i.filename in OWN_ASSETS or not i.filename.startswith("assets/") \
                    or i.filename.startswith("assets/dexopt/"):
                continue
            data = up.read(i.filename)
            if i.filename == "assets/NOTICES.txt":
                data = data.split(b"\n== Mesa ")[0] + notices.encode()
            to = os.path.join(STAGE, *i.filename.split("/"))
            os.makedirs(os.path.dirname(to), exist_ok=True)
            with open(to, "wb") as f:
                f.write(data)
            taken.append(i.filename)
        missing = [n for n in up.namelist() if n.startswith("lib/arm64-v8a/") and not NOT_CARRIED.search(n)
                   and not os.path.exists(os.path.join(lib, os.path.basename(n)))]
    from_gradle = [n for n in missing if os.path.basename(n).startswith("libandroidx.")]
    missing = [n for n in missing if n not in from_gradle]
    if missing:
        sys.exit("build-xlipse: upstream libraries not built here: " + ", ".join(missing))
    for need in ("gpu", "gpu-mac", "gpu-vision", "gpu-watch", "audio", "audio-mac", "airplay", "camera", "daemons",
                 "daemons-mac", "daemons-tv", "gamepad", "hooks-ios", "hooks-tvos", "share"):
        if not any(t.startswith("assets/%s/" % need) for t in taken):
            sys.exit("build-xlipse: the upstream APK has no assets/" + need)
    print("from iDroid %s: %d files" % (UPSTREAM_VERSION, len(taken)))
    shutil.copy(os.path.join(ROOT, "LICENSE"), os.path.join(STAGE, "assets", "LICENSE"))
    shutil.copy(os.path.join(ROOT, "build", "boot_chime.mp3"), os.path.join(STAGE, "assets", "boot_chime.mp3"))

    ks = os.path.join(ROOT, "build", "xlipse.keystore")
    if not os.path.exists(ks):
        sys.exit("build-xlipse: no build/xlipse.keystore: an update must be signed with the key of the installed Xlipse")
    env = dict(os.environ, ANDROID_HOME=S, ANDROID_SDK_ROOT=S)
    gradle = os.environ.get("GRADLE") or os.path.join(ROOT, "gradlew" + (".bat" if os.name == "nt" else ""))
    run([gradle, "--console=plain", ":app:assembleRelease"], cwd=ROOT, env=env)
    apk = os.path.join(OUT, "xlipse.apk")
    shutil.copy(os.path.join(ROOT, "build", "gradle", "app", "outputs", "apk", "release", "app-release.apk"), apk)
    with zipfile.ZipFile(apk) as z:
        packed = set(z.namelist())
    for name in from_gradle:
        if name not in packed:
            sys.exit("build-xlipse: missing from the package: " + name)
    for top, _, files in os.walk(STAGE):
        for f in files:
            name = os.path.relpath(os.path.join(top, f), STAGE).replace(os.sep, "/")
            if name.startswith(("lib/", "assets/")) and name not in packed:
                sys.exit("build-xlipse: missing from the package: " + name)
    print("build-xlipse:", apk, os.path.getsize(apk), "bytes, version", VERSION_NAME, "(" + VERSION_CODE + ")")


if __name__ == "__main__":
    main()
