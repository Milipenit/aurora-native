// Aurora native v2: считает FPS игры и отдаёт статус в Java через JNI
#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cstdint>
#include <cctype>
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

static EGLBoolean hook_swap(EGLDisplay d, EGLSurface s) {
    g_frames.fetch_add(1, std::memory_order_relaxed);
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

extern "C" JNIEXPORT jstring JNICALL Java_aurora_Overlay_scan(JNIEnv* env, jclass) {
    std::string out;
    dl_iterate_phdr(scan_syms, &out);
    if (out.empty()) out = "libminecraftpe не найдена";
    if (out.size() > 20000) out.resize(20000);
    return env->NewStringUTF(out.c_str());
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
