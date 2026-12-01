"""Apply the scratch additions (range trace, capture, state restore) to a copy of src/video/m2geo.c."""
import sys
p = sys.argv[1]; s = open(p).read()
s = '#include <stdlib.h>\n#include <string.h>\n#include "model2.h"\n' + s
a = "        if (parsed - 1 == m2geo_trace_frame) {   /* capture"
assert s.count(a) == 1
b = ("        static int rlo = -2, rhi = -2;   /* scratch: M2_GEOTRACE_RANGE=lo-hi traces every list in the range */\n"
     "        if (rlo == -2) { const char *e = getenv(\"M2_GEOTRACE_RANGE\"); rlo = rhi = -1; if (e) sscanf(e, \"%d-%d\", &rlo, &rhi); }\n"
     "        if (n == 0 && (int)parsed - 1 >= rlo && (int)parsed - 1 <= rhi) { extern M2 m2; fprintf(stderr, \"FRAME %d vblank %llu vc %u\n\", (int)parsed - 1, (unsigned long long)m2.frame, (unsigned)m2.videocontrol); }\n"
     "        if (parsed - 1 == m2geo_trace_frame || ((int)parsed - 1 >= rlo && (int)parsed - 1 <= rhi)) {   /* capture")
s = s.replace(a, b)
old = open('m2geo_range_old.c').read()
i0 = old.index("    {   /* scratch: M2_CAPTURE"); i1 = old.index("    S = src;\n    F = out;", i0)
cap = old[i0:i1]
a = "    S = src;\n    F = out;"
assert s.count(a) == 1; s = s.replace(a, cap + a)
s += old[old.index("\n/* scratch: the cabinet visualizer restores"):]
open(p, 'w').write(s)
