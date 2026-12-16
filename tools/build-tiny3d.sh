#!/usr/bin/env bash
# Linux PSL1GHT. Rebuild the two Tiny3D units corrected in wargio/tiny3D#19.
# libtiny3d.a from the November SDK is still used for the other translation units.
set -euo pipefail
rev=f4ff63944c2a3220860f26f51e1fa55c7690e6c9
sdk=${PS3DEV:?PS3DEV is required}
dir="$PWD/build/tiny3d-$rev"
mkdir -p "$dir/include" "$dir/source" build/obj
while read -r blob rel; do
    out="$dir/$rel"
    if [[ ! -f "$out" ]] || [[ "$(git hash-object --no-filters "$out")" != "$blob" ]]; then
        curl --proto '=https' --proto-redir '=https' --fail --location --silent --show-error --retry 3 \
            "https://raw.githubusercontent.com/wargio/tiny3D/$rev/lib/$rel" -o "$out"
    fi
    [[ "$(git hash-object --no-filters "$out")" == "$blob" ]] || { echo "Unexpected Tiny3D source: $rel" >&2; exit 1; }
done <<'PINNED'
0d556b79811b75c319a7f89a500e84e34746708f source/tiny3d.c
365455294d476cdca2283ad22675dce50851193d source/commands.c
dabcf6b4e12374603b2a56dfd3823fbec76cb506 include/tiny3d.h
b1de8f37f8a754fd58c2ff3bbd19b2481991fd91 include/matrix.h
4d4db5e10d745bedb19699a054419e609be7ce52 source/rsxutil.h
1f1dabed1af49509d8f9785dc0c73cf37d50852b source/nv_shaders.h
70deaf35fb735d5c467475875e67367579ffda6d source/vshader_text_normal.vcg.h
35bfeedb39ba5b6ba0bf1ba0862f603e8afcc101 source/buffer.h
644b8677d313a7eee2064ff4c15e66512f196b01 source/commands.h
0092599d0135c6a1d674633804121f0df8115de3 source/rsxtiny.h
868c624e3a01bf6c60ff41295399e1bbce5df51e source/realityVP.h
a1ce5c997df12cfb202339436a683da54d67e28e source/old_nv40.h
92c5552a4baf98bcd255ea806d62d2a54bf5d442 source/list_code.h
PINNED
for unit in tiny3d commands; do
    "$sdk/ppu/bin/ppu-gcc" -O2 -mcpu=cell -mhard-float -mstrict-align -fno-store-merging \
        -fno-tree-slp-vectorize -fno-tree-loop-vectorize -fgnu89-inline -fcommon \
        -DBIGENDIAN -fno-strict-aliasing -I"$dir/include" -I"$sdk/ppu/include" \
        -c "$dir/source/$unit.c" -o "build/obj/rsx-aligned-$unit.o"
done
