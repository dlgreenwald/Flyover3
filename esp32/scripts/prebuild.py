# prebuild.py — PlatformIO pre-build hook:
#   1. regenerate matrix3/common/version.h from matrix3/VERSION
#      (PYTHONHOME/PYTHONPATH are stripped first — the session env
#      leaks AppImage paths that break python3)
#   2. assert TL_PROTO_MAJOR == 1 (the shared-major gate, SPEC §10)
#   3. copy the shared tb_link C sources into src/_gen/tb_link so the
#      firmware links them without touching matrix3/common
Import("env")

import os
import shutil
import subprocess
import sys

PROJ = env.subst("$PROJECT_DIR") if hasattr(env, "subst") else env.get(
    "PROJECT_DIR", os.path.dirname(os.path.abspath(__file__)) + "/..")
MATRIX3 = os.path.abspath(os.path.join(PROJ, ".."))
# absolute include paths for the shared headers (belt and braces with
# the -I flags in platformio.ini)
env.Append(CPPPATH=[os.path.join(MATRIX3, "common"),
                    os.path.join(MATRIX3, "common", "tb_link")])


def clean_env():
    e = dict(os.environ)
    e.pop("PYTHONHOME", None)
    e.pop("PYTHONPATH", None)
    return e


def main():
    gen = os.path.join(MATRIX3, "scripts", "gen_version.py")
    subprocess.run([sys.executable, gen], env=clean_env(), check=True)

    vpath = os.path.join(MATRIX3, "common", "version.h")
    with open(vpath) as f:
        txt = f.read()
    if "#define TL_PROTO_MAJOR        1" not in txt:
        raise RuntimeError("TL_PROTO_MAJOR must be 1 for this pass")

    dst = os.path.join(PROJ, "src", "_gen", "tb_link")
    os.makedirs(dst, exist_ok=True)
    for name in ("link.c", "crc32.c"):
        src = os.path.join(MATRIX3, "common", "tb_link", name)
        d = os.path.join(dst, name)
        if not os.path.exists(d) or (
            os.path.getmtime(src) > os.path.getmtime(d)
            and open(src).read() != open(d).read()
        ):
            shutil.copy2(src, d)
            print("copied %s" % name)

    # 4. the framework patch USE_ESP_IDF_LOG needs (scripts/patch_esp_log.py)
    subprocess.run([sys.executable,
                    os.path.join(MATRIX3, "esp32", "scripts",
                                 "patch_esp_log.py")],
                   env=clean_env(), check=True)


main()
