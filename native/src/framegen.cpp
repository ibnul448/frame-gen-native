// Frame generation di dalam proses game (GLES3): dipanggil dari hook eglSwapBuffers.
// Per frame game baru C (sebelumnya P): tampilkan N frame = (N-1) hasil interpolasi + C,
// dijadwalkan lewat EGL_ANDROID_presentation_time agar jaraknya rata.
#include "common.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <time.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <mutex>
#include <algorithm>
#include <android/log.h>

#define TAG "FrameGenNative"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

typedef EGLBoolean (*SwapFn)(EGLDisplay, EGLSurface);
typedef EGLBoolean (*SwapDmgFn)(EGLDisplay, EGLSurface, EGLint*, EGLint);
typedef __eglMustCastToProperFunctionPointerType (*GetProcFn)(const char*);
typedef EGLBoolean (*PtimeFn)(EGLDisplay, EGLSurface, EGLnsecsANDROID);

static SwapFn real_swap = nullptr;
static SwapDmgFn real_swap_dmg = nullptr;
static GetProcFn real_getproc = nullptr;
static PtimeFn p_ptime = nullptr;

static void init_real() {
    static std::once_flag once;
    std::call_once(once, [] {
        void* h = dlopen("libEGL.so", RTLD_NOW);
        real_swap = (SwapFn)dlsym(h, "eglSwapBuffers");
        real_swap_dmg = (SwapDmgFn)dlsym(h, "eglSwapBuffersWithDamageKHR");
        real_getproc = (GetProcFn)dlsym(h, "eglGetProcAddress");
        if (real_getproc) p_ptime = (PtimeFn)real_getproc("eglPresentationTimeANDROID");
        LOGI("real_swap=%p dmg=%p ptime=%p", (void*)real_swap, (void*)real_swap_dmg, (void*)p_ptime);
    });
}

static int64_t now_ns() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}
static void sleep_until(int64_t t) {
    timespec ts;
    ts.tv_sec = (time_t)(t / 1000000000LL);
    ts.tv_nsec = (long)(t % 1000000000LL);
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
}

// ---------------------------------------------------------------- shaders
static const char* VS = R"GLSL(#version 300 es
out vec2 uv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    uv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

static const char* FS_BLIT = R"GLSL(#version 300 es
precision mediump float;
uniform sampler2D uTex;
in vec2 uv;
out vec4 o;
void main() { o = vec4(texture(uTex, uv).rgb, 1.0); }
)GLSL";

static const char* FS_ME = R"GLSL(#version 300 es
precision highp float;
precision highp int;
uniform sampler2D uPrev;
uniform sampler2D uCur;
uniform sampler2D uPrevMv;
uniform ivec2 uSize;
uniform ivec2 uMvSize;
uniform int uJump;
out vec4 o;
float P[16];
float bestS;
ivec2 best;
float lumC(ivec2 p) {
    p = clamp(p, ivec2(0), uSize - ivec2(1));
    return dot(texelFetch(uCur, p, 0).rgb, vec3(0.299, 0.587, 0.114));
}
float sad(ivec2 c, ivec2 d) {
    float s = 0.0;
    for (int j = 0; j < 4; j++) {
        for (int i = 0; i < 4; i++) {
            s += abs(P[j * 4 + i] - lumC(c + ivec2(i * 2 - 3, j * 2 - 3) + d));
        }
    }
    return s * 0.0625;
}
void tryD(ivec2 c, ivec2 d) {
    d = clamp(d, ivec2(-23), ivec2(23));
    float s = sad(c, d);
    if (s < bestS) { bestS = s; best = d; }
}
ivec2 fetchMv(ivec2 b) {
    b = clamp(b, ivec2(0), uMvSize - ivec2(1));
    vec2 m = texelFetch(uPrevMv, b, 0).rg;
    return ivec2(floor((m - 0.5) * 48.0 + 0.5));
}
void main() {
    ivec2 b = ivec2(gl_FragCoord.xy);
    ivec2 c = b * 8 + ivec2(4);
    for (int j = 0; j < 4; j++) {
        for (int i = 0; i < 4; i++) {
            ivec2 q = clamp(c + ivec2(i * 2 - 3, j * 2 - 3), ivec2(0), uSize - ivec2(1));
            P[j * 4 + i] = dot(texelFetch(uPrev, q, 0).rgb, vec3(0.299, 0.587, 0.114));
        }
    }
    float zero = sad(c, ivec2(0));
    bestS = zero * 0.92;
    best = ivec2(0);
    tryD(c, fetchMv(b));
    tryD(c, fetchMv(b + ivec2(1, 0)));
    tryD(c, fetchMv(b + ivec2(-1, 0)));
    tryD(c, fetchMv(b + ivec2(0, 1)));
    tryD(c, fetchMv(b + ivec2(0, -1)));
    if (uJump > 0) {
        int j = uJump;
        tryD(c, ivec2(j, 0)); tryD(c, ivec2(-j, 0)); tryD(c, ivec2(0, j)); tryD(c, ivec2(0, -j));
        tryD(c, ivec2(j, j)); tryD(c, ivec2(j, -j)); tryD(c, ivec2(-j, j)); tryD(c, ivec2(-j, -j));
    }
    ivec2 ctr = best;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            if (x == 0 && y == 0) continue;
            tryD(c, ctr + ivec2(x, y) * 2);
        }
    }
    ctr = best;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            if (x == 0 && y == 0) continue;
            tryD(c, ctr + ivec2(x, y));
        }
    }
    float conf = min(bestS, zero);
    o = vec4(vec2(best) / 48.0 + 0.5, clamp(conf * 4.0, 0.0, 1.0), 1.0);
}
)GLSL";

static const char* FS_INTERP = R"GLSL(#version 300 es
precision highp float;
uniform sampler2D uPrev;
uniform sampler2D uCur;
uniform sampler2D uMv;
uniform vec2 uInv;
uniform vec2 uMvScale;
uniform float uT;
uniform float uNoMv;
in vec2 uv;
out vec4 o;
void main() {
    vec3 m = texture(uMv, uv * uMvScale).rgb;
    vec2 d = (m.xy - 0.5) * 48.0 * uInv * (1.0 - uNoMv);
    vec3 a = texture(uPrev, uv - d * uT).rgb;
    vec3 b = texture(uCur, uv + d * (1.0 - uT)).rgb;
    vec3 mc = mix(a, b, uT);
    vec3 p0 = texture(uPrev, uv).rgb;
    vec3 c0 = texture(uCur, uv).rgb;
    float err = mix(max(length(a - b), m.b), length(a - b), uNoMv);
    float w = smoothstep(0.12, 0.35, err);
    vec3 fb = mix(p0, c0, uT);
    o = vec4(mix(mc, fb, w), 1.0);
}
)GLSL";

// ---------------------------------------------------------------- state GL game
struct GLState {
    GLint prog, vao, active, readFb, drawFb, readBuf, vp[4], tex[3], smp[3];
    GLboolean scissor, blend, depth, stencil, cull, dither, rd, a2c, cmask[4], dmask;
};

static void save_state(GLState& s) {
    glGetIntegerv(GL_CURRENT_PROGRAM, &s.prog);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &s.vao);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &s.active);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s.readFb);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s.drawFb);
    glGetIntegerv(GL_READ_BUFFER, &s.readBuf);
    glGetIntegerv(GL_VIEWPORT, s.vp);
    for (int u = 0; u < 3; u++) {
        glActiveTexture(GL_TEXTURE0 + u);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &s.tex[u]);
        glGetIntegerv(GL_SAMPLER_BINDING, &s.smp[u]);
    }
    glActiveTexture((GLenum)s.active);
    s.scissor = glIsEnabled(GL_SCISSOR_TEST);
    s.blend = glIsEnabled(GL_BLEND);
    s.depth = glIsEnabled(GL_DEPTH_TEST);
    s.stencil = glIsEnabled(GL_STENCIL_TEST);
    s.cull = glIsEnabled(GL_CULL_FACE);
    s.dither = glIsEnabled(GL_DITHER);
    s.rd = glIsEnabled(GL_RASTERIZER_DISCARD);
    s.a2c = glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glGetBooleanv(GL_COLOR_WRITEMASK, s.cmask);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &s.dmask);
}

static void en(GLenum cap, GLboolean on) { if (on) glEnable(cap); else glDisable(cap); }

static void restore_state(const GLState& s) {
    glUseProgram((GLuint)s.prog);
    glBindVertexArray((GLuint)s.vao);
    for (int u = 0; u < 3; u++) {
        glActiveTexture(GL_TEXTURE0 + u);
        glBindTexture(GL_TEXTURE_2D, (GLuint)s.tex[u]);
        glBindSampler((GLuint)u, (GLuint)s.smp[u]);
    }
    glActiveTexture((GLenum)s.active);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)s.readFb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)s.drawFb);
    glReadBuffer((GLenum)s.readBuf);
    glViewport(s.vp[0], s.vp[1], s.vp[2], s.vp[3]);
    en(GL_SCISSOR_TEST, s.scissor);
    en(GL_BLEND, s.blend);
    en(GL_DEPTH_TEST, s.depth);
    en(GL_STENCIL_TEST, s.stencil);
    en(GL_CULL_FACE, s.cull);
    en(GL_DITHER, s.dither);
    en(GL_RASTERIZER_DISCARD, s.rd);
    en(GL_SAMPLE_ALPHA_TO_COVERAGE, s.a2c);
    glColorMask(s.cmask[0], s.cmask[1], s.cmask[2], s.cmask[3]);
    glDepthMask(s.dmask);
}

// ---------------------------------------------------------------- engine
struct FG {
    bool inited = false, bad = false;
    EGLDisplay dpy = EGL_NO_DISPLAY;
    EGLSurface surf = EGL_NO_SURFACE;
    EGLContext ctx = EGL_NO_CONTEXT;
    int W = 0, H = 0, meDiv = 2, meW = 0, meH = 0, mvW = 0, mvH = 0;
    GLuint tex[2] = {0, 0}, fbo[2] = {0, 0}, low[2] = {0, 0}, lowFbo[2] = {0, 0}, mv[2] = {0, 0}, mvFbo[2] = {0, 0};
    GLuint vao = 0, pMe = 0, pInterp = 0, pBlit = 0;
    int cur = 0, prev = 1, mvIdx = 0, mvLast = 0;
    bool parity = false;
    int captured = 0;
    int64_t lastEntry = 0;
    float ema = 0.f;
    int curN = 1, candLast = 1, candCount = 0, lvl = 0;
    float baseT = 0.f;
    int bad2 = 0, calm = 0;
    int64_t lastStat = 0;
    int srcCount = 0, outCount = 0;
    int otherBig = 0;
};
static FG G;

static GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        LOGE("shader error: %s", log);
        return 0;
    }
    return s;
}

static GLuint make_prog(const char* fs) {
    GLuint v = compile(GL_VERTEX_SHADER, VS);
    GLuint f = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { LOGE("link error"); return 0; }
    return p;
}

static GLuint mk_tex(int w, int h) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

static GLuint mk_fbo(GLuint tex) {
    GLuint f;
    glGenFramebuffers(1, &f);
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    return f;
}

static bool init_gl(EGLDisplay dpy, EGLSurface surf, EGLContext ctx, int w, int h) {
    G.dpy = dpy; G.surf = surf; G.ctx = ctx; G.W = w; G.H = h;
    G.meDiv = g_cfg.quality >= 2 ? 1 : (g_cfg.quality == 1 ? 2 : 4);
    G.meW = (w + G.meDiv - 1) / G.meDiv;
    G.meH = (h + G.meDiv - 1) / G.meDiv;
    G.mvW = (G.meW + 7) / 8;
    G.mvH = (G.meH + 7) / 8;

    G.pBlit = make_prog(FS_BLIT);
    G.pMe = make_prog(FS_ME);
    G.pInterp = make_prog(FS_INTERP);
    if (!G.pBlit || !G.pMe || !G.pInterp) return false;

    glGenVertexArrays(1, &G.vao);
    for (int i = 0; i < 2; i++) {
        G.tex[i] = mk_tex(w, h);
        G.fbo[i] = mk_fbo(G.tex[i]);
        if (G.meDiv > 1) {
            G.low[i] = mk_tex(G.meW, G.meH);
            G.lowFbo[i] = mk_fbo(G.low[i]);
        }
        G.mv[i] = mk_tex(G.mvW, G.mvH);
        G.mvFbo[i] = mk_fbo(G.mv[i]);
        glClearColor(0.5f, 0.5f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    G.inited = true;
    LOGI("init %dx%d  ME 1/%d  mult=%d profil=%s refresh=%d", w, h, G.meDiv, g_cfg.mult,
         g_cfg.profile.c_str(), g_cfg.refresh);
    return true;
}

static void prep_draw(int vw, int vh) {
    glBindVertexArray(G.vao);
    for (int u = 0; u < 3; u++) { glActiveTexture(GL_TEXTURE0 + u); glBindSampler((GLuint)u, 0); }
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST); glDisable(GL_CULL_FACE); glDisable(GL_DITHER);
    glDisable(GL_RASTERIZER_DISCARD); glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(0, 0, vw, vh);
}

static void bind_tex(int unit, GLuint t) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, t);
}

static void capture_frame() {
    G.prev = G.cur;
    G.cur = 1 - G.cur;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, G.fbo[G.cur]);
    glBlitFramebuffer(0, 0, G.W, G.H, 0, 0, G.W, G.H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    G.captured++;
}

static void downsample(int idx) {
    glBindFramebuffer(GL_FRAMEBUFFER, G.lowFbo[idx]);
    prep_draw(G.meW, G.meH);
    glUseProgram(G.pBlit);
    bind_tex(0, G.tex[idx]);
    glUniform1i(glGetUniformLocation(G.pBlit, "uTex"), 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void motion_estimate() {
    int w = G.mvIdx, r = 1 - G.mvIdx;
    glBindFramebuffer(GL_FRAMEBUFFER, G.mvFbo[w]);
    prep_draw(G.mvW, G.mvH);
    glUseProgram(G.pMe);
    bind_tex(0, G.meDiv > 1 ? G.low[G.prev] : G.tex[G.prev]);
    bind_tex(1, G.meDiv > 1 ? G.low[G.cur] : G.tex[G.cur]);
    bind_tex(2, G.mv[r]);
    glUniform1i(glGetUniformLocation(G.pMe, "uPrev"), 0);
    glUniform1i(glGetUniformLocation(G.pMe, "uCur"), 1);
    glUniform1i(glGetUniformLocation(G.pMe, "uPrevMv"), 2);
    glUniform2i(glGetUniformLocation(G.pMe, "uSize"), G.meW, G.meH);
    glUniform2i(glGetUniformLocation(G.pMe, "uMvSize"), G.mvW, G.mvH);
    G.parity = !G.parity;
    int base = g_cfg.quality == 0 ? 6 : (g_cfg.quality >= 2 ? 10 : 8);
    int jump = G.lvl >= 1 ? 0 : (G.parity ? base * 2 : base);
    glUniform1i(glGetUniformLocation(G.pMe, "uJump"), jump);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    G.mvLast = w;
    G.mvIdx = r;
}

static void draw_interp(float t) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    prep_draw(G.W, G.H);
    glUseProgram(G.pInterp);
    bind_tex(0, G.tex[G.prev]);
    bind_tex(1, G.tex[G.cur]);
    bind_tex(2, G.mv[G.mvLast]);
    glUniform1i(glGetUniformLocation(G.pInterp, "uPrev"), 0);
    glUniform1i(glGetUniformLocation(G.pInterp, "uCur"), 1);
    glUniform1i(glGetUniformLocation(G.pInterp, "uMv"), 2);
    glUniform1f(glGetUniformLocation(G.pInterp, "uT"), t);
    glUniform2f(glGetUniformLocation(G.pInterp, "uInv"), 1.f / G.meW, 1.f / G.meH);
    glUniform2f(glGetUniformLocation(G.pInterp, "uMvScale"), G.meW / (8.f * G.mvW), G.meH / (8.f * G.mvH));
    glUniform1f(glGetUniformLocation(G.pInterp, "uNoMv"), G.lvl >= 2 ? 1.f : 0.f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void draw_cur() {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    prep_draw(G.W, G.H);
    glUseProgram(G.pBlit);
    bind_tex(0, G.tex[G.cur]);
    glUniform1i(glGetUniformLocation(G.pBlit, "uTex"), 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void present_at(EGLDisplay dpy, EGLSurface surf, int64_t target) {
    if (p_ptime) p_ptime(dpy, surf, (EGLnsecsANDROID)target);
    else sleep_until(target);
}

static void write_stats(float src, float out) {
    char path[256];
    snprintf(path, sizeof(path), "/data/data/%s/cache/fg_stats.txt", g_cfg.pkg.c_str());
    FILE* f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "game %.0f fps -> tampil %.0f fps  [x%d / maks x%d] beban L%d  (%dx%d, ME 1/%d, %dHz)",
            src, out, G.curN, g_cfg.mult, G.lvl, G.W, G.H, G.meDiv, g_cfg.refresh);
    fclose(f);
}

static void tick_stats(int64_t now) {
    if (G.lastStat == 0) { G.lastStat = now; return; }
    if (now - G.lastStat < 1000000000LL) return;
    float dt = (float)(now - G.lastStat) / 1e9f;
    float src = G.srcCount / dt, out = G.outCount / dt;
    // governor: game melambat >25% dibanding sebelum aktif => turunkan beban
    if (G.curN >= 2 && G.baseT > 0.f) {
        if (G.ema > G.baseT * 1.25f) {
            if (++G.bad2 >= 2) { if (G.lvl < 3) G.lvl++; G.bad2 = 0; G.calm = 0; }
        } else {
            G.bad2 = 0;
            if (G.lvl > 0 && G.ema <= G.baseT * 1.10f && ++G.calm >= 10) { G.lvl--; G.calm = 0; }
        }
    } else if (G.lvl > 0) {
        if (++G.calm >= 10) { G.lvl--; G.calm = 0; }
    }
    write_stats(src, out);
    G.srcCount = 0; G.outCount = 0; G.lastStat = now;
}

static EGLBoolean handle(EGLDisplay dpy, EGLSurface surf, EGLint* rects, EGLint nrects, bool dmg) {
    init_real();
    auto orig = [&]() -> EGLBoolean {
        if (dmg && real_swap_dmg) return real_swap_dmg(dpy, surf, rects, nrects);
        return real_swap(dpy, surf);
    };
    if (!real_swap) return eglSwapBuffers(dpy, surf);
    if (!g_cfg.enabled || G.bad) return orig();

    EGLContext ctx = eglGetCurrentContext();
    if (ctx == EGL_NO_CONTEXT) return orig();

    if (!G.inited) {
        EGLint w = 0, h = 0;
        eglQuerySurface(dpy, surf, EGL_WIDTH, &w);
        eglQuerySurface(dpy, surf, EGL_HEIGHT, &h);
        if ((long)w * (long)h < 400000L) return orig();
        EGLint ver = 0;
        eglQueryContext(dpy, ctx, EGL_CONTEXT_CLIENT_VERSION, &ver);
        if (ver < 3) { G.bad = true; LOGE("konteks GLES < 3, dinonaktifkan"); return orig(); }
        GLState st;
        save_state(st);
        bool ok = init_gl(dpy, surf, ctx, w, h);
        restore_state(st);
        if (!ok) { G.bad = true; return orig(); }
    }
    if (surf != G.surf || ctx != G.ctx) {
        EGLint w = 0, h = 0;
        eglQuerySurface(dpy, surf, EGL_WIDTH, &w);
        eglQuerySurface(dpy, surf, EGL_HEIGHT, &h);
        if ((long)w * (long)h >= 400000L && ++G.otherBig > 90) {   // surface utama dibuat ulang (resume)
            G = FG();
        }
        return orig();
    }
    G.otherBig = 0;

    const int64_t now = now_ns();
    const int64_t vsync = (int64_t)(1e9 / (double)g_cfg.refresh);

    if (G.lastEntry) {
        float dt = (float)(now - G.lastEntry);
        if (dt > 250e6f) { G.ema = 0.f; G.curN = 1; G.candCount = 0; G.captured = 0; }
        else G.ema = (G.ema == 0.f) ? dt : G.ema * 0.85f + dt * 0.15f;
    }
    G.lastEntry = now;
    G.srcCount++;
    G.outCount++;           // frame asli selalu ditampilkan
    tick_stats(now);

    if (G.curN < 2) G.baseT = G.ema;

    int raw = 1;
    if (G.ema > 0.f) raw = (int)floorf(G.ema / (float)vsync + 0.12f);
    raw = std::max(1, std::min(raw, g_cfg.mult));
    if (G.lvl >= 3 || G.ema <= 0.f || raw < 2) {
        G.captured = 0;
        G.curN = 1;
        return orig();
    }

    GLState st;
    save_state(st);
    capture_frame();
    if (G.meDiv > 1 && G.lvl < 2) downsample(G.cur);

    if (raw < G.curN) { G.curN = raw; G.candCount = 0; }
    else if (raw > G.curN) {
        if (raw == G.candLast) G.candCount++; else { G.candLast = raw; G.candCount = 1; }
        if (G.candCount >= 8) { G.curN = raw; G.candCount = 0; }
    } else G.candCount = 0;

    if (G.curN < 2 || G.captured < 3) {
        restore_state(st);
        return orig();
    }

    if (G.lvl < 2) motion_estimate();
    const int n = G.curN;
    const int64_t interval = (int64_t)(G.ema / (float)n);
    for (int k = 1; k < n; k++) {
        draw_interp((float)k / (float)n);
        present_at(dpy, surf, now + (int64_t)(k - 1) * interval);
        real_swap(dpy, surf);
        G.outCount++;
    }
    draw_cur();
    restore_state(st);
    if (p_ptime) p_ptime(dpy, surf, (EGLnsecsANDROID)(now + (int64_t)(n - 1) * interval));
    else sleep_until(now + (int64_t)(n - 1) * interval);
    return orig();
}

extern "C" {

EGLBoolean fg_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    return handle(dpy, surf, nullptr, 0, false);
}

EGLBoolean fg_eglSwapBuffersWithDamage(EGLDisplay dpy, EGLSurface surf, EGLint* rects, EGLint n) {
    return handle(dpy, surf, rects, n, true);
}

__eglMustCastToProperFunctionPointerType fg_eglGetProcAddress(const char* name) {
    init_real();
    if (name) {
        if (strcmp(name, "eglSwapBuffers") == 0) return (__eglMustCastToProperFunctionPointerType)&fg_eglSwapBuffers;
        if (strcmp(name, "eglSwapBuffersWithDamageKHR") == 0)
            return (__eglMustCastToProperFunctionPointerType)&fg_eglSwapBuffersWithDamage;
    }
    return real_getproc ? real_getproc(name) : nullptr;
}

}
