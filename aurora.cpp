// Aurora native v2: считает FPS игры и отдаёт статус в Java через JNI
#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cstdint>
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

// Вызывается из Java (aurora.Overlay.status)
extern "C" JNIEXPORT jstring JNICALL Java_aurora_Overlay_status(JNIEnv* env, jclass) {
    return env->NewStringUTF(status_json().c_str());
}

__attribute__((constructor)) static void on_load() {
    std::thread(fps_thread).detach();
    std::thread(init_thread).detach();
    LOG("aurora loaded");
}
