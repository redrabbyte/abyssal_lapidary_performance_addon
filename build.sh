# Builds the add-on:  sh build.sh [folder]      makes everything the game needs in that folder (default: out): d3d11.dll and perf_addon\ with shaders, recipes and settings.
# Copy both next to the game's program (GCMC\Binaries\Win64), or build right into that folder; a perf_addon.ini that is already there stays.
# sh build.sh <folder> dll    only the d3d11.dll
# Needs a gcc for 64-bit Windows (e.g. w64devkit) on the PATH, and Windows for its shader compiler (d3dcompiler_47.dll).
# src/exports was made from the Windows d3d11.dll:  python gen_exports.py C:/Windows/System32/d3d11.dll src/exports
O=${1:-$(dirname "$0")/out}; mkdir -p "$O" && O=$(cd "$O" && pwd) && cd "$(dirname "$0")" || exit 1
( cd src && gcc -O2 -Wall -Wextra -Wno-cast-function-type -Wno-incompatible-pointer-types -shared -static -s -o "$O/d3d11.dll" main.c exports/names.c exports/stubs.S exports/exports.def -luuid -ldxguid ) || exit 1
[ "$2" = dll ] && exit 0
mkdir -p "$O/perf_addon/shaders" && gcc -O2 -Wall -Wextra -static -s -o compile_shaders.exe compile_shaders.c -ld3dcompiler_47 && ./compile_shaders.exe hlsl "$O/perf_addon/shaders" || exit 1
rm -rf "$O/perf_addon/recipes"; cp -r recipes "$O/perf_addon/" || exit 1      # from these the add-on makes the rest of the shaders, with parts of the player's game (src/recipes.h)
[ -e "$O/perf_addon/perf_addon.ini" ] || cp perf_addon.ini "$O/perf_addon/"
