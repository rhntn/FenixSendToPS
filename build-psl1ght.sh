#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
sdk=${PS3DEV:?Set PS3DEV to the PSL1GHT and ps3dev installation}
tools=${PS3_PKG_TOOLS:?Set PS3_PKG_TOOLS to the PS3 SDK host tools bin directory}
bear=${BEARSSL_SOURCE:?Set BEARSSL_SOURCE to the BearSSL source directory}
export PS3DEV="$sdk" PSL1GHT="$sdk" PORTLIBS="$sdk/portlibs/ppu"
export PATH="$sdk/ppu/bin:$sdk/bin:$PATH"
cc="$sdk/ppu/bin/ppu-gcc"
ar="$sdk/ppu/bin/ppu-ar"
mkdir -p build/{obj,tls,package}
bash tools/build-tiny3d.sh
cp -a pkgfiles/. build/package/
"$tools/sfo" --fromxml sfo.xml build/package/PARAM.SFO
"$tools/sfo" validate build/package/PARAM.SFO
"$cc" --version | head -1
flags=(-Icompat -std=gnu99 -fstack-usage -O2 -mcpu=cell -mhard-float -fcommon -mstrict-align "-I$sdk/ppu/include" "-I$PORTLIBS/include" "-I$PORTLIBS/include/freetype2" -Iinclude)
jobs=()
for p in source/*.c; do
 name=$(basename "${p%.c}")
 "$cc" "${flags[@]}" -Werror=implicit-function-declaration -c "$p" -o "build/obj/$name.o" & jobs+=("$!")
done
bad=0; for j in "${jobs[@]}"; do wait "$j" || bad=1; done
((bad == 0)) || exit 1
export cc bear
{ printf '%s\0' tls/fx_tls.c; find "$bear/src" -name '*.c' -type f -print0; } |
 xargs -0 -n1 -P8 bash -c '
   p=$1; n=${p#"$bear/src/"}; n=${n//\//_}
   "$cc" -std=c99 -fstack-usage -O2 -mcpu=cell -mhard-float -mstrict-align -ffunction-sections -fdata-sections -DBR_POWER8=0 -DBR_USE_URANDOM=0 -DBR_USE_WIN32_RAND=0 -DBR_USE_UNIX_TIME=0 -DBR_USE_WIN32_TIME=0 -I"$bear/inc" -I"$bear/src" -Iinclude -c "$p" -o "build/tls/${n%.c}.o"' _
"$ar" rcs build/libfenix_tls.a build/tls/*.o
"$cc" -mcpu=cell -Wl,-Map,build/fenix.map -o build/fenix.elf build/obj/*.o build/libfenix_tls.a "-L$sdk/ppu/lib" "-L$PORTLIBS/lib" -Wl,--start-group -lya2d -lfont3d -ltiny3d -lfreetype -lz -lsimdmath -lgcm_sys -lrsx -lio -lsysutil -lrt -llv2 -lpngdec -ljpgdec -lsysmodule -lsysfs -lnetctl -lnet -lstdc++ -lm -Wl,--end-group
"$sdk/bin/sprxlinker" build/fenix.elf
cid=UP0001-PSDROP001_00-0000000000000000
"$sdk/bin/make_self_npdrm" build/fenix.elf build/package/USRDIR/EBOOT.BIN "$cid"
pkg="$PWD/build/Fenix-Send-to-PS-PS3-01.12.pkg"
"$tools/pkg" "--contentid=$cid" build/package "$pkg"
"$tools/package_finalize" "$pkg"
