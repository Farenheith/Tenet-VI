#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the PengVIn port: pengvin/build/libtenet_vi.so
#
# Compiles the upstream plugin sources (tests, lab and the D3D12 effect excluded) together
# with the port layer in pengvin/src, against the compat headers in pengvin/include and the
# SDK headers copied verbatim from the upstream release into pengvin/include/gen.
set -eu
cd "$(dirname "$0")/.."

mkdir -p pengvin/include/gen pengvin/build

# The SDK headers Tenet's sources include, verbatim from the upstream release: their native
# ids match the PengVIn native ViceHook SDK one for one (both come from the same ScriptHook
# VI NativeDB, and the port's natives were verified identical by hash).
cp SDK/inc/natives.h SDK/inc/types.h SDK/inc/nativecaller.h pengvin/include/gen/

# Vulkan effect shaders: GLSL -> SPIR-V with glslc, then embedded as C word arrays in
# pengvin/build/<name>_spv.h so the mod carries its shaders and links no libvulkan. SPIR-V is a
# stream of 32-bit words, so it is emitted as `unsigned int` (naturally aligned for pCode).
glslc -O pengvin/shaders/fullscreen.vert -o pengvin/build/fullscreen.spv
glslc -O pengvin/shaders/grade.frag -o pengvin/build/grade.spv
glslc -O pengvin/shaders/tint.frag -o pengvin/build/tint.spv
python3 - <<'PY'
for name in ("fullscreen", "grade", "tint"):
    data = open("pengvin/build/%s.spv" % name, "rb").read()
    assert len(data) % 4 == 0, name
    words = ",".join(str(int.from_bytes(data[i:i + 4], "little")) for i in range(0, len(data), 4))
    with open("pengvin/build/%s_spv.h" % name, "w") as f:
        f.write("static const unsigned int %s_spv[] = {%s};\n" % (name, words))
        f.write("static const unsigned int %s_spv_bytes = %d;\n" % (name, len(data)))
PY

UPSTREAM="src/plugin.cpp src/world.cpp src/poses.cpp src/particles.cpp src/explosions.cpp \
src/audio.cpp src/stats.cpp src/tasks.cpp src/police.cpp src/clothes.cpp"

PORT="pengvin/src/entry.cpp pengvin/src/vh_shim.cpp pengvin/src/fibers.cpp \
pengvin/src/fault_guard.cpp pengvin/src/win32.cpp pengvin/src/vk_effect.cpp \
pengvin/src/effect_stub.cpp"

g++ -std=c++17 -O2 -fPIC -shared -DPENGVIN_NATIVE \
    -fvisibility=hidden -pthread \
    -I pengvin/include -I pengvin/include/gen -I pengvin/build -I src \
    -maccumulate-outgoing-args -fno-gnu-unique \
    -Wno-shadow -Wno-unused-function -Wno-unused-variable -Wno-comment \
    $UPSTREAM $PORT \
    -o pengvin/build/libtenet_vi.so

echo '--- exported symbols (pengvin_mod_entry alone) ---'
nm -D --defined-only pengvin/build/libtenet_vi.so | grep -E ' [TWti] ' || echo '(none)'
echo '--- runtime deps ---'
if ldd pengvin/build/libtenet_vi.so 2>/dev/null | grep -qi 'not found'; then
    echo 'MISSING LIBRARIES:'
    ldd pengvin/build/libtenet_vi.so | grep -i 'not found'
    exit 1
fi
echo 'all resolved'
ls -la pengvin/build/libtenet_vi.so
echo "built: pengvin/build/libtenet_vi.so"