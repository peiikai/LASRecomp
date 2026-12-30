#!/bin/sh
# SPIR-V validation of the shader translator's Vulkan output: every program of the instruction-semantics test
# (tools/test_translate_ops.c) translated to GLSL as a vertex, fragment and compute shader, compiled with glslc and
# checked with spirv-val, for Vulkan 1.3 (the backend's target: runtime/nvn/vulkan/shaders.c) and again for Vulkan 1.0
# (the oldest one on Android, without subgroups). Lists every shader that fails. (The shipped shader list, runtime/nvn/shader_variants.txt, holds only hashes: the shaders
# themselves are in the player's game files, which CI never has.)
# usage: tools/test_spirv_val.sh      (needs clang, glslc and spirv-val: Ubuntu glslc + spirv-tools, macOS
#                                       brew install shaderc spirv-tools)
set -e
cd "$(dirname "$0")/.."
OUT=build/test_spirv_val
rm -rf "$OUT"
mkdir -p "$OUT"
CC=${CC:-clang}
$CC -O1 -Wall tools/test_translate_ops.c runtime/nvn/maxwell/translate.c -o "$OUT/gen" -lm
set +e
validate() {  # <Vulkan version> <the generator's option>
V=$1
D="$OUT/$V"
mkdir -p "$D/glsl" "$D/spv"
TFAIL=0
"$OUT/gen" "$2" "$D/glsl" || TFAIL=1
total=0
failed=""
for src in "$D"/glsl/*.vert "$D"/glsl/*.frag "$D"/glsl/*.comp; do
  [ -f "$src" ] || continue
  total=$((total + 1))
  base=$(basename "$src")
  id=${base%.*}
  name=$(grep "^${id} " "$D/glsl/names.txt" | cut -d' ' -f2-)
  spv="$D/spv/$base.spv"
  if ! glslc --target-env=vulkan$V -o "$spv" "$src" > "$D/spv/$base.log" 2>&1; then
    failed="$failed
  $base ($name): glslc: $(head -n 3 "$D/spv/$base.log" | tr '\n' ' ')"
  elif ! spirv-val --target-env vulkan$V "$spv" > "$D/spv/$base.log" 2>&1; then
    failed="$failed
  $base ($name): spirv-val: $(head -n 3 "$D/spv/$base.log" | tr '\n' ' ')"
  fi
done
nfail=$(printf '%s' "$failed" | grep -c .)
echo "SPIR-V validation (Vulkan $V): $total shaders, $nfail failed"
if [ -n "$failed" ]; then
  echo "Failed shaders (GLSL and logs in $D):$failed"
fi
[ "$total" -gt 0 ] && [ "$nfail" -eq 0 ] && [ "$TFAIL" -eq 0 ]
}
FAIL=0
validate 1.3 --glsl || FAIL=1
validate 1.0 --glsl10 || FAIL=1
exit $FAIL
