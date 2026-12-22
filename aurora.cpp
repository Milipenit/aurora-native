// Aurora native v2: считает FPS игры и отдаёт статус в Java через JNI
#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cstdint>
#include <cctype>
#include <cstdio>
#include <mutex>
#include <cmath>
#include <sys/uio.h>
#include <vector>
#include <cstring>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "Aurora", __VA_ARGS__)

static std::atomic<int> g_frames{0};
static std::atomic<int> g_fps{0};
static std::atomic<int> g_slots{0};
static std::atomic<int> g_stage{0};  // 0 загружена, 1 ждёт игру, 2 подключена, 3 ошибка

typedef EGLBoolean (*swap_t)(EGLDisplay, EGLSurface);
static swap_t g_orig = nullptr;

// ---- Экранные эффекты: яркость (гамма) и приближение, рисуем поверх кадра перед показом ----
static std::atomic<float> g_gamma{1.0f};
static std::atomic<float> g_zoom{1.0f};
static std::atomic<bool> g_fx{false};
static bool g_fxBad = false;
static GLuint g_prog = 0, g_tex = 0, g_vao = 0;
static int g_tw = 0, g_th = 0;

static GLuint compile(GLenum type, const char* src) {
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) { glDeleteShader(sh); return 0; }
    return sh;
}

static bool fx_init() {
    const char* vs = "#version 300 es\nout vec2 uv;\nvoid main(){vec2 p=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));uv=p;gl_Position=vec4(p*2.0-1.0,0.0,1.0);}\n";
    const char* fs = "#version 300 es\nprecision mediump float;\nin vec2 uv;\nout vec4 c;\nuniform sampler2D t;\nuniform float g;\nuniform float z;\nvoid main(){vec2 u=(uv-0.5)/z+0.5;vec3 col=texture(t,u).rgb;col=pow(col,vec3(1.0/g));c=vec4(col,1.0);}\n";
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return false;
    g_prog = glCreateProgram();
    glAttachShader(g_prog, v);
    glAttachShader(g_prog, f);
    glLinkProgram(g_prog);
    GLint ok = 0;
    glGetProgramiv(g_prog, GL_LINK_STATUS, &ok);
    glDeleteShader(v);
    glDeleteShader(f);
    if (!ok) return false;
    glGenTextures(1, &g_tex);
    glGenVertexArrays(1, &g_vao);
    return true;
}

static void fx_draw(EGLDisplay d, EGLSurface s) {
    if (g_fxBad) return;
    EGLint w = 0, h = 0;
    eglQuerySurface(d, s, EGL_WIDTH, &w);
    eglQuerySurface(d, s, EGL_HEIGHT, &h);
    if (w <= 0 || h <= 0) return;
    GLint prog = 0, at = 0, tex = 0, vao = 0, fbD = 0, fbR = 0, vp[4] = {0, 0, 0, 0};
    GLboolean cm[4] = {1, 1, 1, 1};
    glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &at);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbD);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &fbR);
    glGetIntegerv(GL_VIEWPORT, vp);
    glGetBooleanv(GL_COLOR_WRITEMASK, cm);
    GLboolean dt = glIsEnabled(GL_DEPTH_TEST), bl = glIsEnabled(GL_BLEND), cf = glIsEnabled(GL_CULL_FACE),
              sc = glIsEnabled(GL_SCISSOR_TEST), st = glIsEnabled(GL_STENCIL_TEST);

    if (!g_prog && !fx_init()) { g_fxBad = true; LOG("fx init failed"); }
    else {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, g_tex);
        if (g_tw != w || g_th != h) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            g_tw = w; g_th = h;
        }
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
        glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE);
        glDisable(GL_SCISSOR_TEST); glDisable(GL_STENCIL_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glViewport(0, 0, w, h);
        glUseProgram(g_prog);
        glUniform1i(glGetUniformLocation(g_prog, "t"), 0);
        glUniform1f(glGetUniformLocation(g_prog, "g"), g_gamma.load());
        glUniform1f(glGetUniformLocation(g_prog, "z"), g_zoom.load());
        glBindVertexArray(g_vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    glBindVertexArray(vao);
    glUseProgram(prog);
    glBindTexture(GL_TEXTURE_2D, tex);
    glActiveTexture(at);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbD);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbR);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    glColorMask(cm[0], cm[1], cm[2], cm[3]);
    if (dt) glEnable(GL_DEPTH_TEST);
    if (bl) glEnable(GL_BLEND);
    if (cf) glEnable(GL_CULL_FACE);
    if (sc) glEnable(GL_SCISSOR_TEST);
    if (st) glEnable(GL_STENCIL_TEST);
}

static EGLBoolean hook_swap(EGLDisplay d, EGLSurface s) {
    g_frames.fetch_add(1, std::memory_order_relaxed);
    if (g_fx.load()) fx_draw(d, s);
    return g_orig(d, s);
}

struct Ctx { void* target; int patched; };

// Ищем адрес eglSwapBuffers только в защищённой области (GOT) libminecraftpe.so
static int scan_cb(struct dl_phdr_info* info, size_t, void* data) {
    Ctx* c = (Ctx*)data;
    if (!info->dlpi_name || !strstr(info->dlpi_name, "libminecraftpe")) return 0;
    uintptr_t ps = (uintptr_t)sysconf(_SC_PAGESIZE);
    for (int i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr)& p = info->dlpi_phdr[i];
        if (p.p_type != PT_GNU_RELRO) continue;
        uintptr_t start = ((uintptr_t)info->dlpi_addr + p.p_vaddr + 7) & ~(uintptr_t)7;
        uintptr_t end = (uintptr_t)info->dlpi_addr + p.p_vaddr + p.p_memsz;
        for (uintptr_t a = start; a + 8 <= end; a += 8) {
            void** slot = (void**)a;
            if (*slot == c->target) {
                uintptr_t page = a & ~(ps - 1);
                if (mprotect((void*)page, ps, PROT_READ | PROT_WRITE) == 0) {
                    *slot = (void*)hook_swap;
                    mprotect((void*)page, ps, PROT_READ);
                    c->patched++;
                }
            }
        }
    }
    return 0;
}

static void init_thread() {
    g_stage = 1;
    std::this_thread::sleep_for(std::chrono::seconds(25));  // даём игре полностью загрузиться
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    void* sym = egl ? dlsym(egl, "eglSwapBuffers") : nullptr;
    if (!sym) { g_stage = 3; LOG("eglSwapBuffers not found"); return; }
    g_orig = (swap_t)sym;
    for (int i = 0; i < 60; i++) {
        Ctx c{sym, 0};
        dl_iterate_phdr(scan_cb, &c);
        if (c.patched > 0) { g_slots = c.patched; g_stage = 2; LOG("hooked %d slots", c.patched); return; }
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }
    g_stage = 3;
    LOG("hook failed: slot not found");
}

static void fps_thread() {
    auto last = std::chrono::steady_clock::now();
    while (true) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        auto now = std::chrono::steady_clock::now();
        long ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count();
        last = now;
        int f = g_frames.exchange(0);
        if (ms > 0) g_fps = (int)(f * 1000L / ms);
    }
}

static std::string status_json() {
    return "{\"fps\":" + std::to_string(g_fps.load()) +
           ",\"stage\":" + std::to_string(g_stage.load()) +
           ",\"slots\":" + std::to_string(g_slots.load()) + "}";
}

// Диагностика: ищем в таблице имён libminecraftpe.so нужные слова
static bool has(const char* s, const char* k) {
    for (; *s; s++) {
        const char *a = s, *b = k;
        while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
        if (!*b) return true;
    }
    return false;
}

static int scan_syms(struct dl_phdr_info* info, size_t, void* data) {
    std::string* out = (std::string*)data;
    if (!info->dlpi_name || !strstr(info->dlpi_name, "libminecraftpe")) return 0;
    const ElfW(Dyn)* dyn = nullptr;
    for (int i = 0; i < info->dlpi_phnum; i++)
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC)
            dyn = (const ElfW(Dyn)*)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
    if (!dyn) { *out += "нет таблицы dynamic\n"; return 1; }
    uintptr_t str = 0; size_t strsz = 0;
    for (; dyn->d_tag != DT_NULL; dyn++) {
        if (dyn->d_tag == DT_STRTAB) str = dyn->d_un.d_ptr;
        if (dyn->d_tag == DT_STRSZ) strsz = dyn->d_un.d_val;
    }
    if (str && str < (uintptr_t)info->dlpi_addr) str += info->dlpi_addr;
    if (!str || !strsz) { *out += "нет таблицы имён\n"; return 1; }
    static const char* K[] = {"Gamma", "FieldOfView", "Fov", "Brightness", "NightVision", "SkyColor",
                              "Sky", "Zoom", "Sprint", "Sneak", "Lightmap", "Fog", "Weather", "TimeOfDay", "Latency"};
    const int N = 15;
    int cnt[N] = {0};
    std::string lines[N];
    int total = 0, mangled = 0;
    const char* p = (const char*)str;
    const char* end = p + strsz;
    while (p < end) {
        size_t len = strnlen(p, (size_t)(end - p));
        if (len > 0) {
            total++;
            if (!strncmp(p, "_ZN", 3)) mangled++;
            for (int k = 0; k < N; k++) {
                if (has(p, K[k])) {
                    if (cnt[k]++ < 6) lines[k] += std::string("   ") + std::string(p, len > 110 ? 110 : len) + "\n";
                    break;
                }
            }
        }
        p += len + 1;
    }
    *out += "Имён в таблице: " + std::to_string(total) + ", из них C++ (_ZN): " + std::to_string(mangled) + "\n";
    for (int k = 0; k < N; k++) *out += std::string("[") + K[k] + "] найдено: " + std::to_string(cnt[k]) + "\n" + lines[k];
    return 1;
}

// Ищем в памяти процесса названия настроек игры (как в options.txt) и показываем, что рядом.
// Работает в фоне, смотрит только анонимную память (куча) и только уже загруженные страницы.
static std::mutex g_optMx;
static std::string g_optRes;
static std::atomic<int> g_optState{0};  // 0 не запускали, 1 идёт, 2 готово

static std::string hexs(const unsigned char* p, size_t n) {
    static const char* H = "0123456789abcdef";
    std::string o;
    for (size_t i = 0; i < n; i++) { o += H[p[i] >> 4]; o += H[p[i] & 15]; if (i % 4 == 3) o += ' '; }
    return o;
}

static void opts_worker() {
    static const char* K[] = {"gfx_field_of_view", "gfx_gamma", "ctrl_sprintonmovement"};
    std::string out;
    int hits[3] = {0, 0, 0}, good[3] = {0, 0, 0};
    size_t scanned = 0;
    std::string summ;
    const size_t PG = 4096, CAP = (size_t)1536 << 20;
    FILE* f = fopen("/proc/self/maps", "r");
    if (f) {
        char line[600];
        while (fgets(line, sizeof line, f) && scanned < CAP) {
            unsigned long a = 0, b = 0; char perm[8] = {0};
            if (sscanf(line, "%lx-%lx %7s", &a, &b, perm) != 3 || perm[0] != 'r' || perm[1] != 'w') continue;
            if (strchr(line, '/') || strstr(line, "[vvar]") || strstr(line, "dmabuf") || strstr(line, "kgsl") || strstr(line, "mali")) continue;
            size_t len = (size_t)(b - a), pages = (len + PG - 1) / PG;
            std::vector<unsigned char> vec(pages);
            if (mincore((void*)a, len, vec.data()) != 0) continue;
            size_t i = 0;
            while (i < pages) {
                if (!(vec[i] & 1)) { i++; continue; }
                size_t j = i;
                while (j < pages && (vec[j] & 1)) j++;
                const unsigned char* base = (const unsigned char*)(a + i * PG);
                size_t rl = (j - i) * PG;
                scanned += rl;
                for (int k = 0; k < 3; k++) {
                    size_t kl = strlen(K[k]);
                    const unsigned char* p = base;
                    size_t left = rl;
                    while (left >= kl) {
                        const unsigned char* q = (const unsigned char*)memmem(p, left, K[k], kl);
                        if (!q) break;
                        hits[k]++;
                        if (!((q > base && q[-1] == '[') || ((size_t)(base + rl - q) > kl && q[kl] == ']')) && good[k] < 5) {
                            good[k]++;
                            out += std::string("[") + K[k] + "] #" + std::to_string(good[k]) + "\n";
                            const unsigned char* lo = (q - 192 >= base) ? q - 192 : base;
                            const unsigned char* hi = (q + 192 + kl <= base + rl) ? q + 192 + kl : base + rl;
                            for (const unsigned char* t = (const unsigned char*)(((uintptr_t)lo + 3) & ~(uintptr_t)3); t + 4 <= hi; t += 4) {
                                float v; memcpy(&v, t, 4);
                                if (!(v == v) || !((v >= 0.001f && v <= 1000.f) || (v <= -0.001f && v >= -1000.f))) continue;
                                bool pr = true;
                                for (int z = 0; z < 4; z++) if (t[z] < 0x20 || t[z] > 0x7e) pr = false;
                                if (pr) continue;
                                char b[40]; snprintf(b, sizeof b, "%+d=%.3g ", (int)(t - q), v);
                                out += b;
                                if (k == 0 && fabsf(v - 83.f) < 0.01f) summ += std::string("FOV 83 в окне #") + std::to_string(good[k]) + " смещение " + std::to_string((int)(t - q)) + "\n";
                                if (k == 1 && (fabsf(v - 0.73f) < 0.006f || fabsf(v - 73.f) < 0.06f)) summ += std::string("ЯРКОСТЬ 73 в окне #") + std::to_string(good[k]) + " смещение " + std::to_string((int)(t - q)) + " значение " + b + "\n";
                            }
                            out += "\n";
                        }
                        p = q + kl; left = (size_t)(base + rl - p);
                    }
                }
                i = j;
            }
        }
        fclose(f);
    }
    std::string head = "Найдено: fov=" + std::to_string(hits[0]) + " gamma=" + std::to_string(hits[1]) +
                       " sprint=" + std::to_string(hits[2]) + " (просмотрено МБ: " + std::to_string(scanned >> 20) + ")\n";
    out = head + (summ.empty() ? std::string("ПОДСКАЗКА: значения 83/73 рядом с названиями не найдены\n") : "ПОДСКАЗКА:\n" + summ) + out;
    if (out.size() > 20000) out.resize(20000);
    std::lock_guard<std::mutex> lk(g_optMx);
    g_optRes = out;
    g_optState = 2;
}

extern "C" JNIEXPORT jstring JNICALL Java_aurora_Overlay_scanOpts(JNIEnv* env, jclass) {
    if (g_optState.load() != 1) { g_optState = 1; std::thread(opts_worker).detach(); }
    return env->NewStringUTF("идёт поиск...");
}

extern "C" JNIEXPORT jstring JNICALL Java_aurora_Overlay_scanOptsResult(JNIEnv* env, jclass) {
    if (g_optState.load() != 2) return env->NewStringUTF("идёт поиск...");
    std::lock_guard<std::mutex> lk(g_optMx);
    return env->NewStringUTF(g_optRes.c_str());
}

// ---- Поиск ячейки настройки по значению (FOV или яркость): ищем число, потом сужаем ----
struct Cand { uintptr_t a; float sc; };
static std::vector<Cand> g_cand;
static std::mutex g_valMx;
static std::atomic<int> g_valState{0};
static std::string g_valMsg;

static bool rd4(uintptr_t a, float* v) {
    struct iovec l = {v, 4}, rr = {(void*)a, 4};
    return process_vm_readv(getpid(), &l, 1, &rr, 1, 0) == 4;
}
static bool wr4(uintptr_t a, float v) {
    struct iovec l = {&v, 4}, rr = {(void*)a, 4};
    return process_vm_writev(getpid(), &l, 1, &rr, 1, 0) == 4;
}
static bool nearf(float x, float t) {
    float tol = 0.0005f * (fabsf(t) > 1.f ? fabsf(t) : 1.f);
    return fabsf(x - t) < tol;
}

static void val_worker(float v, bool first) {
    std::vector<Cand> out;
    const float tg[2] = {v, v / 100.f}, sc[2] = {1.f, 0.01f};
    if (first) {
        FILE* f = fopen("/proc/self/maps", "r");
        const size_t PG = 4096, CAP = 400000;
        if (f) {
            char line[600];
            while (fgets(line, sizeof line, f) && out.size() < CAP) {
                unsigned long a = 0, b = 0; char perm[8] = {0};
                if (sscanf(line, "%lx-%lx %7s", &a, &b, perm) != 3 || perm[0] != 'r' || perm[1] != 'w') continue;
                if (strchr(line, '/') || strstr(line, "[vvar]") || strstr(line, "dmabuf") || strstr(line, "kgsl") || strstr(line, "mali")) continue;
                size_t len = (size_t)(b - a), pages = (len + PG - 1) / PG;
                std::vector<unsigned char> vec(pages);
                if (mincore((void*)a, len, vec.data()) != 0) continue;
                for (size_t i = 0; i < pages && out.size() < CAP; i++) {
                    if (!(vec[i] & 1)) continue;
                    const float* p = (const float*)(a + i * PG);
                    for (size_t k = 0; k < PG / 4; k++) {
                        float x = p[k];
                        for (int t = 0; t < 2; t++)
                            if (nearf(x, tg[t])) out.push_back({(uintptr_t)(p + k), sc[t]});
                    }
                }
            }
            fclose(f);
        }
    } else {
        std::vector<Cand> cur;
        { std::lock_guard<std::mutex> lk(g_valMx); cur = g_cand; }
        for (const Cand& c : cur) {
            float x;
            if (rd4(c.a, &x) && nearf(x, v * c.sc)) out.push_back(c);
        }
    }
    std::string msg = "Кандидатов: " + std::to_string(out.size()) + "\n";
    for (size_t i = 0; i < out.size() && i < 12; i++) {
        float x = 0; rd4(out[i].a, &x);
        char b[80]; snprintf(b, sizeof b, "%lx  значение %.4g  масштаб %.2f\n", (unsigned long)out[i].a, x, out[i].sc);
        msg += b;
    }
    std::lock_guard<std::mutex> lk(g_valMx);
    g_cand = out; g_valMsg = msg; g_valState = 2;
}

extern "C" JNIEXPORT jstring JNICALL Java_aurora_Overlay_valFirst(JNIEnv* env, jclass, jfloat v) {
    if (g_valState.load() != 1) { g_valState = 1; std::thread(val_worker, (float)v, true).detach(); }
    return env->NewStringUTF("идёт поиск...");
}
extern "C" JNIEXPORT jstring JNICALL Java_aurora_Overlay_valNext(JNIEnv* env, jclass, jfloat v) {
    if (g_valState.load() != 1) { g_valState = 1; std::thread(val_worker, (float)v, false).detach(); }
    return env->NewStringUTF("идёт поиск...");
}
extern "C" JNIEXPORT jstring JNICALL Java_aurora_Overlay_valResult(JNIEnv* env, jclass) {
    if (g_valState.load() != 2) return env->NewStringUTF("идёт поиск...");
    std::lock_guard<std::mutex> lk(g_valMx);
    return env->NewStringUTF(g_valMsg.c_str());
}
extern "C" JNIEXPORT jstring JNICALL Java_aurora_Overlay_valWrite(JNIEnv* env, jclass, jfloat v) {
    if (v < 0.f) v = 0.f;
    if (v > 200.f) v = 200.f;
    std::lock_guard<std::mutex> lk(g_valMx);
    size_t n = g_cand.size();
    if (n == 0) return env->NewStringUTF("нет кандидатов, сначала «Найти»");
    if (n > 24) return env->NewStringUTF(("слишком много кандидатов: " + std::to_string(n) + ", сузь поиск").c_str());
    int ok = 0;
    for (const Cand& c : g_cand) if (wr4(c.a, v * c.sc)) ok++;
    return env->NewStringUTF(("записано в " + std::to_string(ok) + " из " + std::to_string(n)).c_str());
}

extern "C" JNIEXPORT jstring JNICALL Java_aurora_Overlay_scan(JNIEnv* env, jclass) {
    std::string out;
    dl_iterate_phdr(scan_syms, &out);
    if (out.empty()) out = "libminecraftpe не найдена";
    if (out.size() > 20000) out.resize(20000);
    return env->NewStringUTF(out.c_str());
}

extern "C" JNIEXPORT void JNICALL Java_aurora_Overlay_setFx(JNIEnv*, jclass, jfloat gamma, jfloat zoom) {
    g_gamma = gamma < 1.0f ? 1.0f : (gamma > 3.0f ? 3.0f : gamma);
    g_zoom = zoom < 1.0f ? 1.0f : (zoom > 5.0f ? 5.0f : zoom);
    g_fx = (g_gamma.load() > 1.001f || g_zoom.load() > 1.001f);
}

// Вызывается из Java (aurora.Overlay.status)
extern "C" JNIEXPORT jstring JNICALL Java_aurora_Overlay_status(JNIEnv* env, jclass) {
    return env->NewStringUTF(status_json().c_str());
}

__attribute__((constructor)) static void on_load() {
    std::thread(fps_thread).detach();
    std::thread(init_thread).detach();
    LOG("aurora loaded");
}
