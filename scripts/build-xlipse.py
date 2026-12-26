# SPDX-License-Identifier: GPL-3.0-or-later
import glob, hashlib, os, re, shutil, subprocess, sys, urllib.request, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "build", "xlipse")
UPSTREAM_URL = "https://github.com/tiann/iDroid/releases/download/v0.7.1/iDroid-v0.7.1.apk"
UPSTREAM = os.path.join(ROOT, "build", "upstream", "iDroid-v0.7.1.apk")
UPSTREAM_SHA256 = "3efc60c073416c7b2c94468dd976b61822ce7494e96ad98542eaa8526798588c"
PHONE_GPU_URL = "https://github.com/tiann/iDroid/releases/download/v0.5/iDroid-v0.5.apk"
PHONE_GPU = os.path.join(ROOT, "build", "upstream", "iDroid-v0.5.apk")
PHONE_GPU_SHA256 = "6e5079828526072a94c3fdef3dc7671f366d9bcd2f9b557ef8b2d9fefd0860c8"
PHONE_GPU_ASSET = "assets/gpu/"
SHARE_URL = "https://github.com/tiann/iDroid/releases/download/v0.9/iDroid-v0.9.apk"
SHARE_APK = os.path.join(ROOT, "build", "upstream", "iDroid-v0.9.apk")
SHARE_SHA256 = "49f8665ef99dd0d9f5d407e0a7d55725eb0d819b5b9f0d488eff7c5fd57e9a4b"
SHARE_ASSETS = ("assets/share/", "assets/daemons/idroid-sensors.dylib", "assets/daemons/idroid-map-snapshot.dylib")
RVG = os.path.join(ROOT, "work", "src", "reims-vgpu")
PACKAGE = "dev.xlipse.panel"
M2V = os.path.join(ROOT, "work", "src", "metal2vulkan")
VERSION_NAME = os.environ.get("VERSION_NAME", "0.12-xlipse48")
VERSION_CODE = os.environ.get("VERSION_CODE", "600")
RUST_TARGET = "aarch64-linux-android"
PREBUILT_ASSET = re.compile(r"assets/(?!LICENSE$)")
GUEST_BUILT = {
    "assets/daemons/idroid-installd": ("build/guest-installer/idroid-installd", zipfile.ZIP_DEFLATED),
    "assets/daemons/idroid-pkgclient": ("build/guest-installer/idroid-pkgclient", zipfile.ZIP_DEFLATED),
    "assets/daemons/idroid-location": ("build/guest-location/idroid-location", zipfile.ZIP_DEFLATED),
    "assets/sileo/jb.tar.gz": ("build/guest-sileo/jb.tar.gz", zipfile.ZIP_STORED),
}
NOT_CARRIED = {"libvulkan_freedreno.so", "libidroid_vulkan.so", "libgsl_alloc_hook.so", "libhook_impl.so",
               "libmain_hook.so", "libfile_redirect_hook.so"}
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
         "--no-default-features", "--features", "vulkan", "--", "-C", "link-arg=-Wl,-soname,libreims_vgpu.so"], cwd=RVG, env=env)
    run([cargo, "build", "--release", "--target", RUST_TARGET, "-p", "reims-vgpu-c", "-p", "reims-vgpu-vulkan",
         "--no-default-features", "--features", "reims-vgpu-c/vulkan", "--bin", "reims-vgpu-compile"], cwd=RVG, env=env)
    built = os.path.join(env["CARGO_TARGET_DIR"], RUST_TARGET, "release")
    strip = os.path.join(llvm, "llvm-strip" + EXE)
    run([strip, "-o", os.path.join(lib, "libreims_vgpu.so"), os.path.join(built, "libreims_vgpu_c.so")])
    run([strip, "-o", os.path.join(lib, "libreims_vgpu_compile.so"), os.path.join(built, "reims-vgpu-compile")])


def version_key(name):
    return [int(x) if x.isdigit() else x for x in re.split(r"[.-]", name)]


def main():
    S = sdk()
    bt = os.path.join(S, "build-tools", sorted(os.listdir(os.path.join(S, "build-tools")), key=version_key)[-1])
    jar = next((os.path.join(S, "platforms", d, "android.jar") for d in ("android-37.0", "android-37", "android-36")
              if os.path.exists(os.path.join(S, "platforms", d, "android.jar"))), None)
    if jar is None:
        sys.exit("build-xlipse: no android.jar (install Android SDK Platform 37)")
    ndk = os.environ.get("ANDROID_NDK") or os.path.join(S, "ndk", sorted(os.listdir(os.path.join(S, "ndk")), key=version_key)[-1])
    llvm = glob.glob(os.path.join(ndk, "toolchains", "llvm", "prebuilt", "*", "bin"))[0]
    clang, clangxx = os.path.join(llvm, "clang" + EXE), os.path.join(llvm, "clang++" + EXE)
    tool = lambda n: os.path.join(bt, n + (".bat" if os.name == "nt" and n in ("d8", "apksigner") else EXE))
    page = ["-Wl,-z,max-page-size=16384"]
    for p in (jar, clang):
        if not os.path.exists(p):
            sys.exit("build-xlipse: missing " + p)

    shutil.rmtree(OUT, ignore_errors=True)
    for d in ("obj", "classes", "dex", "gen", "lib/arm64-v8a"):
        os.makedirs(os.path.join(OUT, d), exist_ok=True)
    lib = os.path.join(OUT, "lib", "arm64-v8a")

    if not os.path.exists(UPSTREAM):
        os.makedirs(os.path.dirname(UPSTREAM), exist_ok=True)
        print("downloading", UPSTREAM_URL)
        urllib.request.urlretrieve(UPSTREAM_URL, UPSTREAM + ".part")
        os.replace(UPSTREAM + ".part", UPSTREAM)
    digest = hashlib.sha256(open(UPSTREAM, "rb").read()).hexdigest()
    if digest != UPSTREAM_SHA256:
        sys.exit("build-xlipse: %s is not the v0.7.1 release (sha256 %s)" % (UPSTREAM, digest))
    if not os.path.exists(PHONE_GPU):
        print("downloading", PHONE_GPU_URL)
        urllib.request.urlretrieve(PHONE_GPU_URL, PHONE_GPU + ".part")
        os.replace(PHONE_GPU + ".part", PHONE_GPU)
    digest = hashlib.sha256(open(PHONE_GPU, "rb").read()).hexdigest()
    if digest != PHONE_GPU_SHA256:
        sys.exit("build-xlipse: %s is not the v0.5 release (sha256 %s)" % (PHONE_GPU, digest))
    if not os.path.exists(SHARE_APK):
        print("downloading", SHARE_URL)
        urllib.request.urlretrieve(SHARE_URL, SHARE_APK + ".part")
        os.replace(SHARE_APK + ".part", SHARE_APK)
    digest = hashlib.sha256(open(SHARE_APK, "rb").read()).hexdigest()
    if digest != SHARE_SHA256:
        sys.exit("build-xlipse: %s is not the v0.9 release (sha256 %s)" % (SHARE_APK, digest))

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
    run([clangxx, "--target=aarch64-linux-android33", "-static"] + page + ["-o", os.path.join(lib, "libikernel.so")] + objs)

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
                sys.exit("build-xlipse: work/src/reims-vgpu's wire %s is not the v0.7.1 %s's" % (wire.group(1), bundle))
    gpu_libraries(llvm, lib)
    gl = lib
    host = os.path.join(OUT, "obj", "gpu-host")
    run([clangxx, "--target=aarch64-linux-android33", "-std=c++17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
         "-Wno-unused-parameter", "-I" + os.path.join(RVG, "crates", "reims-vgpu-c", "include"),
         "-I" + os.path.join(RVG, "crates", "reims-vgpu-graphics", "include"),
         "-I" + os.path.join(RVG, "guest", "kext", "src"), "-I" + os.path.join(ROOT, "kernel"),
         os.path.join(ROOT, "gpu", "host", "gpu-host.cpp"), "-o", host, "-L" + gl, "-lreims_vgpu",
         "-lmediandk", "-lnativewindow", "-landroid", "-static-libstdc++", "-Wl,-rpath,$ORIGIN/../lib:$ORIGIN"] + page)
    run([os.path.join(llvm, "llvm-strip" + EXE), "-o", os.path.join(lib, "libgpuhost.so"), host])

    res = os.path.join(OUT, "res.zip")
    base = os.path.join(OUT, "base.apk")
    run([tool("aapt2"), "compile", "--dir", os.path.join(ROOT, "app", "res"), "-o", res])
    run([tool("aapt2"), "link", "--debug-mode", "-o", base, "-I", jar,
         "--manifest", os.path.join(ROOT, "app", "AndroidManifest.xml"), "--java", os.path.join(OUT, "gen"),
         "--rename-manifest-package", PACKAGE, "--version-code", VERSION_CODE, "--version-name", VERSION_NAME, res])
    java = [os.path.join(dp, f) for top in (os.path.join(ROOT, "app", "src"), os.path.join(OUT, "gen"))
            for dp, _, fs in os.walk(top) for f in fs if f.endswith(".java")]
    hidden_dir = os.path.join(ROOT, "app", "hidden-api")
    hidden_classes = os.path.join(OUT, "hidden-classes")
    hidden = [os.path.join(dp, f) for dp, _, fs in os.walk(hidden_dir) for f in fs if f.endswith(".java")] \
        if os.path.isdir(hidden_dir) else []
    if hidden:
        run(["javac", "--release", "8", "-Xlint:-options", "-nowarn", "-cp", jar, "-d", hidden_classes] + hidden)
    runtime_jars = sorted(os.path.join(ROOT, "app", "libs", "runtime", f)
                           for f in os.listdir(os.path.join(ROOT, "app", "libs", "runtime"))) \
        if os.path.isdir(os.path.join(ROOT, "app", "libs", "runtime")) else []
    cp = jar + (os.pathsep + hidden_classes if hidden else "") \
        + ("".join(os.pathsep + j for j in runtime_jars))
    run(["javac", "--release", "8", "-Xlint:-options", "-nowarn", "-cp", cp, "-d", os.path.join(OUT, "classes")] + java)
    cj = os.path.join(OUT, "classes.jar")
    with zipfile.ZipFile(cj, "w") as z:
        for dp, _, fs in os.walk(os.path.join(OUT, "classes")):
            for f in fs:
                if f.endswith(".class"):
                    z.write(os.path.join(dp, f), os.path.relpath(os.path.join(dp, f), os.path.join(OUT, "classes")))
    run([tool("d8"), "--lib", jar, "--min-api", "26", "--output", os.path.join(OUT, "dex"), cj] + runtime_jars)

    unsigned = os.path.join(OUT, "unsigned.apk")
    taken = []
    with zipfile.ZipFile(base) as b, zipfile.ZipFile(UPSTREAM) as up, \
            zipfile.ZipFile(unsigned, "w", zipfile.ZIP_DEFLATED) as z:
        for i in b.infolist():
            z.writestr(i, b.read(i.filename))
        for f in sorted(os.listdir(os.path.join(OUT, "dex"))):
            z.write(os.path.join(OUT, "dex", f), f)
        for f in sorted(os.listdir(lib)):
            z.write(os.path.join(lib, f), "lib/arm64-v8a/" + f)
        for name, (path, how) in GUEST_BUILT.items():
            src = os.path.join(ROOT, *path.split("/"))
            if not os.path.isfile(src):
                sys.exit("build-xlipse: no " + path + " (scripts/build-installer.sh, scripts/build-sileo.sh)")
            z.write(src, name, how)
        chime = os.path.join(ROOT, "build", "boot_chime.mp3")
        if os.path.isfile(chime):
            z.write(chime, "assets/boot_chime.mp3", zipfile.ZIP_STORED)
        for i in up.infolist():
            if os.path.basename(i.filename) in NOT_CARRIED or i.filename in GUEST_BUILT \
                    or i.filename.startswith(PHONE_GPU_ASSET):
                continue
            if (i.filename.startswith("lib/arm64-v8a/") and not os.path.exists(os.path.join(lib, os.path.basename(i.filename)))) \
                    or (PREBUILT_ASSET.match(i.filename) and not i.is_dir()):
                data = up.read(i.filename)
                if i.filename == "assets/NOTICES.txt" and b"\n== Mesa " in data:
                    data = data[:data.index(b"\n== Mesa ") + 1]
                z.writestr(i.filename, data, zipfile.ZIP_DEFLATED)
                taken.append(i.filename)
        with zipfile.ZipFile(PHONE_GPU) as phone:
            if PHONE_GPU_ASSET + "reims-graphics.bundle/wire-version-%s" % wire.group(1) not in phone.namelist():
                sys.exit("build-xlipse: the v0.5 phone bundle does not speak wire " + wire.group(1))
            for i in phone.infolist():
                if i.filename.startswith(PHONE_GPU_ASSET) and not i.is_dir():
                    z.writestr(i.filename, phone.read(i.filename), zipfile.ZIP_DEFLATED)
                    taken.append(i.filename)
        with zipfile.ZipFile(SHARE_APK) as share:
            for i in share.infolist():
                if not i.is_dir() and (i.filename.startswith(SHARE_ASSETS[0]) or i.filename in SHARE_ASSETS[1:]):
                    z.writestr(i.filename, share.read(i.filename), zipfile.ZIP_DEFLATED)
                    taken.append(i.filename)
        z.write(os.path.join(ROOT, "LICENSE"), "assets/LICENSE")
        missing = [n for n in up.namelist() if n.startswith("lib/") and n not in z.namelist()
                   and os.path.basename(n) not in NOT_CARRIED]
    print("from upstream:", len(taken), "files;", ", ".join(sorted({t.split('/')[1] if t.startswith('assets/') else os.path.basename(t) for t in taken})))
    if missing:
        sys.exit("build-xlipse: upstream libraries not carried: " + ", ".join(missing))
    for need in ("lib/arm64-v8a/libgpuhost.so", "assets/gpu/", "assets/audio/", "assets/daemons/", "assets/camera/", "assets/clip/",
                 "assets/share/", "assets/gpu-mac/", "assets/gpu-watch/", "assets/audio-mac/", "assets/daemons-mac/"):
        if not any(t.startswith(need) for t in taken) and not os.path.exists(os.path.join(lib, os.path.basename(need))):
            sys.exit("build-xlipse: upstream APK has no " + need)

    aligned = os.path.join(OUT, "aligned.apk")
    run([tool("zipalign"), "-f", "4", unsigned, aligned])
    ks = os.path.join(ROOT, "build", "xlipse.keystore")
    if not os.path.exists(ks):
        keytool = shutil.which("keytool") or os.path.join(os.path.dirname(os.path.realpath(shutil.which("javac"))), "keytool")
        if not shutil.which("keytool") and os.name == "nt":
            keytool = (glob.glob(os.path.join(os.environ.get("JAVA_HOME", ""), "bin", "keytool.exe"))
                       + sorted(glob.glob(r"C:\Program Files\Java\jdk-*\bin\keytool.exe")))[-1]
        run([keytool, "-genkeypair", "-keystore", ks, "-storepass", "android", "-keypass", "android",
             "-alias", "xlipse", "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000",
             "-dname", "CN=Xlipse local build"])
    apk = os.path.join(OUT, "xlipse.apk")
    run([tool("apksigner"), "sign", "--ks", ks, "--ks-pass", "pass:android", "--key-pass", "pass:android",
         "--out", apk, aligned])
    run([tool("apksigner"), "verify", apk])
    print("build-xlipse:", apk, os.path.getsize(apk), "bytes, version", VERSION_NAME, "(" + VERSION_CODE + ")")


if __name__ == "__main__":
    main()
