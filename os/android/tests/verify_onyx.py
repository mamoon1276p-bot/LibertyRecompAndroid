"""Check Onyx-specific safe-mode coverage and driver identity, including APK contents."""
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
import re
import sys
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[3]
sdk = ROOT / "glue/rexglue-sdk-main"
native = sdk / "gta4-recomp/src"
android = ROOT / "os/android/app/src/main"
driver = android / "assets/drivers/onyx"
files = [native / "android/android_power.cpp", sdk / "src/graphics/gta4_native/graphics_system.cpp"]
registry = (native / "gta4_hack_registry.h").read_text(encoding="utf-8")
controls = {name for path in files for name in re.findall(
    r"REXCVAR_DEFINE_\w+\(\s*(onyx_\w+)", path.read_text(encoding="utf-8"))}
assert "onyx_pipeline_lookahead" in controls
for name in controls:
    assert registry.count('{"' + name + '"') == 1, name
print("Onyx safe-mode registry:", sorted(controls))

archive = driver / "Onyx-Vulkan-V1.2.zip"
bridge = (android / "java/com/libertyrecomp/DriverBridge.java").read_text(encoding="utf-8")
data = archive.read_bytes()
info = json.loads((driver / "build-info.json").read_bytes())
assert sha256(data).hexdigest() == info["zip_sha256"] == "1efa5000d457822a7643fe2f001d97d4036849ed525763a6fddc04cc356f32ef"
with ZipFile(BytesIO(data)) as z:
    assert sorted(z.namelist()) == ["libvulkan_onyx.so", "meta.json"]
    meta = z.read("meta.json")
    name = json.loads(meta)["libraryName"]
    assert name == "libvulkan_onyx.so" and json.loads(meta)["minApi"] == 36
    lib = z.read(name)
    assert sha256(lib).hexdigest() == info["driver_sha256"]
    assert lib[:6] == b"\x7fELF\x02\x01" and int.from_bytes(lib[18:20], "little") == 183
    for item in (data, meta, lib):
        assert sha256(item).hexdigest() in bridge
print("Onyx driver, library and metadata verified")
if len(sys.argv) == 2:
    with ZipFile(sys.argv[1]) as app:
        assert app.testzip() is None
        assert app.read("assets/drivers/onyx/" + archive.name) == data
        assert app.read("assets/drivers/onyx/Mesa-license.rst") == (driver / "Mesa-license.rst").read_bytes()
        assert sha256(app.read("assets/drivers/turnip-r6.zip")).hexdigest() in bridge
        for name in ["libmain.so", "librexruntime.so", "librexgpu-gta4-native.so",
                     "libvulkan.so", "libSDL3.so", "libc++_shared.so"]:
            with app.open("lib/arm64-v8a/" + name) as f:
                header = f.read(20)
                assert header[:6] == b"\x7fELF\x02\x01" and header[18:20] == b"\xb7\x00", name
        assert "classes.dex" in app.namelist()
    print("APK payload PASS", sha256(Path(sys.argv[1]).read_bytes()).hexdigest())
