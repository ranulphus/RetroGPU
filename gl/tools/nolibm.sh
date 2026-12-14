#!/bin/sh
# nolibm.sh LIB DJGPP_PREFIX - fail when the DJGPP library LIB calls a function that DJGPP's libm.a defines
# (fdlibm, all software: sqrtf, expf, sinf...). A program linking "-lGL -lm" would take it from there, as libc
# comes last; DOS-GL's maths are the x87's own, mga/x87math.h (hal/include). Run by the gl Makefile on libGL.a.
lib=$1 pfx=$2
nm=$pfx/bin/i586-pc-msdosdjgpp-nm
libm=$pfx/i586-pc-msdosdjgpp/lib/libm.a
export LD_LIBRARY_PATH=$pfx/hostlib
[ -f "$libm" ] || { echo "nolibm: no $libm" >&2; exit 2; }
bad=$({ "$nm" -g --defined-only "$libm" 2>/dev/null | awk 'NF == 3 { print "M", $3 }'
        "$nm" -g "$lib" 2>/dev/null | awk 'NF == 3 { print "D", $3 } NF == 2 && $1 == "U" { print "U", $2 }'; } |
      awk '$1 == "M" { m[$2] = 1 } $1 == "D" { d[$2] = 1 } $1 == "U" { u[$2] = 1 }
           END { for (s in u) if ((s in m) && !(s in d)) print s }' | sort | tr '\n' ' ')
if [ -n "$bad" ]; then
    echo "nolibm: $lib calls libm's $bad- use mga/x87math.h's (mga_sqrtf, mga_expf...)" >&2
    exit 1
fi
