#!/bin/sh
# build both cabinet visualizers: sh build.sh [output folder]   (default: work/export/dx_cabinet/visualizer)
# clang: CLANG_DIR, else tools/llvm*/bin (install.bat), else PATH -- as tools/build.py
set -e
unset INCLUDE LIB
S=$(cd "$(dirname "$0")" && pwd)
R=$(cd "$S/../../.." && pwd)
OUT=${1:-$R/work/export/dx_cabinet/visualizer}
CC=""
for d in "$CLANG_DIR" "$R"/tools/llvm*/bin; do
  if [ -n "$d" ] && [ -f "$d/clang.exe" ]; then CC="$d/clang.exe"; break; fi
done
[ -n "$CC" ] || CC=$(command -v clang) || { echo "no clang found: run install.bat, or set CLANG_DIR"; exit 1; }
SDL=$(ls -d "$R"/tools/sdl3/SDL3-* | sort -r | head -1)
T="$R/work/build/dx_cabinet"; mkdir -p "$T" "$OUT"
python "$S/patch_video.py" "$R/src/video/m2video.c" "$T/m2video_viz.c"   # the renderer copy: bank 2 = the cabinet screen
INC="-I$R/src -I$R/src/video -I$R/src/board -I$R/src/cpu -I$R/src/tgp -I$R/src/snd -I$SDL/include"
CF="-O2 -std=c11 -D_CRT_SECURE_NO_WARNINGS -Wno-deprecated-declarations"
for g in mr manx; do
  if [ $g = mr ]; then D="-DM2_DX"; else D="-DM2_MANX -DNO_MANX -DM2_DX -DCAB_MANX"; fi
  O="$T/o_$g"; mkdir -p "$O"
  "$CC" $CF $INC $D -c "$S/cabviz.c" -o "$O/cabviz.o"
  "$CC" $CF $INC $D -c "$S/cabmenu.c" -o "$O/cabmenu.o"
  "$CC" $CF $INC $D -c "$S/m2geo_viz.c" -o "$O/m2geo_viz.o"
  "$CC" $CF $INC $D -c "$T/m2video_viz.c" -o "$O/m2video.o"
  "$CC" $CF $INC $D -c "$R/src/video/glload.c" -o "$O/glload.o"
  X=""
  if [ $g = manx ]; then "$CC" $CF $INC $D -c "$R/src/board/cabinet.c" -o "$O/cabinet.o"; X="$O/cabinet.o"; fi
  "$CC" "$O/cabviz.o" "$O/cabmenu.o" "$O/m2geo_viz.o" "$O/m2video.o" "$O/glload.o" $X -o "$OUT/cabviz_$g.exe" -lopengl32 -lgdi32 -luser32 -lxinput
done
echo "built: $OUT/cabviz_mr.exe, $OUT/cabviz_manx.exe"
