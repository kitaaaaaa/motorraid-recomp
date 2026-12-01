"""Make the visualizer's copy of src/video/m2video.c: polygons of bank 2 are the cabinet model's screen and show the
game's picture (m2video_viz_screen), lit by nothing (it is the picture on the display)."""
import sys
src, dst = sys.argv[1], sys.argv[2]
s = open(src).read()

a = '    "uniform int uLog2[128];\\n"\n'
assert s.count(a) == 1
s = s.replace(a, a + '    "uniform sampler2D uScreen;   /* bank 2: the cabinet screen (DX cabinet visualizer) */\\n"\n')

a = '    "    if (px.x < vp.x || px.x > vp.y || px.y < vp.z || px.y > vp.w) discard;\\n"\n'
assert s.count(a) == 1
s = s.replace(a, a + '    "    if (bank == 2) { vec2 t = clamp(vUv / 512.0, 0.0, 1.0); oColor = vec4(texture(uScreen, vec2(t.x, 1.0 - t.y)).rgb, 1.0); return; }\\n"\n')

a = '    "uniform sampler2D uScreen;   /* bank 2: the cabinet screen (DX cabinet visualizer) */\\n"\n'
assert s.count(a) == 1
s = s.replace(a, a + '    "uniform sampler2D uArt;   /* bank 3: the cabinet panel art (art.py atlas: r g b = 5-bit colour components) */\\n"\n')
a = '    "    uint objluma = vLum >= 0.0 ? uint(clamp(vLum + 0.5, 0.0, 255.0)) : (uint(h.z) & 0xffu);\\n"\n'
assert s.count(a) == 1
s = s.replace(a, a + ('    "    if (bank == 3) {   /* panel art: each texel a colour, shaded as the game shades a flat polygon of it */\\n"\n'
                      '    "        vec4 at = texture(uArt, clamp(vUv / 512.0, 0.0, 1.0));\\n"\n'
                      '    "        if (at.a < 0.5) discard;\\n"\n'
                      '    "        uvec3 c5 = uvec3(at.rgb * 255.0 + 0.5);\\n"\n'
                      '    "        uint ac = c5.r | (c5.g << 5) | (c5.b << 10), al = objluma >> 2;\\n"\n'
                      '    "        bank = 0;\\n"\n'
                      '    "        vec3 ac3 = vec3(xl(0, ac, al), xl(1, ac, al), xl(2, ac, al));\\n"\n'
                      '    "        if (uGamma != 0) ac3 = floor(max((ac3 - 64.0) * 255.0 / 191.0, 0.0));\\n"\n'
                      '    "        oColor = vec4(ac3 / 255.0, 1.0); return;\\n"\n'
                      '    "    }\\n"\n'))

a = '    "    bank = P[vPoly * 3 + 1].z;\\n"\n'
assert s.count(a) == 1
s = s.replace(a, a + '    "    bool nomip = bank == 4;   /* the cabinet\'s own textured polygons: full detail always (bank 0 otherwise) */\\n"\n'
                     '    "    if (nomip) bank = 0;\\n"\n')
a = '    "    uint objluma = vLum >= 0.0 ? uint(clamp(vLum + 0.5, 0.0, 255.0)) : (uint(h.z) & 0xffu);\\n"\n'
assert s.count(a) == 1
s = s.replace(a, a + '    "    if (nomip && ((h.x >> 14) & 1) != 0) objluma = 255u;   /* the cabinet\'s logos: full brightness from any angle (user) */\\n"\n')
a = '    "        int level = clamp(mml >> 7, 0, maxLevel);\\n"\n'
assert s.count(a) == 1
s = s.replace(a, '    "        int level = nomip ? 0 : clamp(mml >> 7, 0, maxLevel);\\n"\n')
a = '    "        if (mml > 0 && level < maxLevel) t = LERP'
assert s.count(a) == 1
s = s.replace(a, '    "        if (!nomip && mml > 0 && level < maxLevel) t = LERP')
a = '    "        else if (utex && mml < 0)'
assert s.count(a) == 1
s = s.replace(a, '    "        else if (!nomip && utex && mml < 0)')

a = '        glUseProgram(V.polyProg);\n'
assert s.count(a) == 1
s = s.replace(a, a + '''        {   /* the cabinet screen's picture on unit 12 */
            extern GLuint m2video_viz_scr_tex;
            static GLint loc = -2;
            if (loc == -2) loc = glGetUniformLocation(V.polyProg, "uScreen");
            glUniform1i(loc, 12);
            glActiveTexture(GL_TEXTURE0 + 12);
            glBindTexture(GL_TEXTURE_2D, m2video_viz_scr_tex);
            extern GLuint m2video_viz_art_tex;
            static GLint aloc = -2;
            if (aloc == -2) aloc = glGetUniformLocation(V.polyProg, "uArt");
            glUniform1i(aloc, 13);
            glActiveTexture(GL_TEXTURE0 + 13);
            glBindTexture(GL_TEXTURE_2D, m2video_viz_art_tex);
            glActiveTexture(GL_TEXTURE0 + 4);
        }
''')

a = '    glClearColor(0, 0, 0, 1);\n'
assert s.count(a) == 2   # the frame and the window
s = s.replace(a, '    { extern float m2video_viz_bg[3]; glClearColor(m2video_viz_bg[0], m2video_viz_bg[1], m2video_viz_bg[2], 1); }\n')

a = '    "uniform int uHigh, uGamma, uRes, uEx;\\n"\n'
assert s.count(a) == 1
s = s.replace(a, a + '    "uniform int uBg[4];   /* DX cabinet visualizer: [3] = 1 replaces the background (background colour, no 2D layer pixel) with rgb 0-255 */\\n"\n')
a = '    "        if (!hit && (p.x < 0 || p.x >= 496)) { oColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\\n"\n'
assert s.count(a) == 1
s = s.replace(a, '    "        if ((!hit || v == 0u) && uBg[3] != 0) { oColor = vec4(float(uBg[0]), float(uBg[1]), float(uBg[2]), 255.0) / 255.0; return; }\\n"\n' + a)
a = '    glUniform1i(V.uHigh, 0);\n'
assert s.count(a) == 1
s = s.replace(a, a + '    { extern float m2video_viz_bg[3]; extern int m2video_viz_bg_on; static GLint loc = -2; if (loc == -2) loc = glGetUniformLocation(V.prog, "uBg");\n'
                     '      GLint b[4] = { (GLint)(m2video_viz_bg[0] * 255), (GLint)(m2video_viz_bg[1] * 255), (GLint)(m2video_viz_bg[2] * 255), m2video_viz_bg_on }; glUniform1iv(loc, 4, b); }\n')

s += '''
/* DX cabinet visualizer: the background colour (B key in cabviz) */
float m2video_viz_bg[3];
int m2video_viz_bg_on;

/* DX cabinet visualizer: the cabinet panel art atlas (top-down RGBA rows, r g b = 5-bit components) */
GLuint m2video_viz_art_tex;
void m2video_viz_art(const void *rgba, int w, int h)
{
    if (!m2video_viz_art_tex) glGenTextures(1, &m2video_viz_art_tex);
    glActiveTexture(GL_TEXTURE0 + 13);
    glBindTexture(GL_TEXTURE_2D, m2video_viz_art_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);   /* texture filtering off */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F);   /* GL_CLAMP_TO_EDGE */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glActiveTexture(GL_TEXTURE0 + 4);
}

/* DX cabinet visualizer: the picture the cabinet model's screen shows (bottom-up BGRA rows) */
GLuint m2video_viz_scr_tex;
void m2video_viz_screen(const void *bgra, int w, int h)
{
    if (!m2video_viz_scr_tex) {
        glGenTextures(1, &m2video_viz_scr_tex);
        glActiveTexture(GL_TEXTURE0 + 12);
        glBindTexture(GL_TEXTURE_2D, m2video_viz_scr_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);   /* texture filtering off */
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F);   /* GL_CLAMP_TO_EDGE */
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
    }
    glActiveTexture(GL_TEXTURE0 + 12);
    glBindTexture(GL_TEXTURE_2D, m2video_viz_scr_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, 0x80E1 /* GL_BGRA */, GL_UNSIGNED_BYTE, bgra);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glActiveTexture(GL_TEXTURE0 + 4);
}
'''
open(dst, 'w').write(s)
print('ok')
