// Aurora native: считает FPS игры и отдаёт его меню на 127.0.0.1:38211
#include <android/log.h>
#include <EGL/egl.h>
#include <dlfcn.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include "dobby.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "Aurora", __VA_ARGS__)

static std::atomic<int> g_frames{0};
static std::atomic<int> g_fps{0};

typedef EGLBoolean (*swap_t)(EGLDisplay, EGLSurface);
static swap_t g_orig = nullptr;

// Вызывается при каждом кадре игры
static EGLBoolean hook_swap(EGLDisplay d, EGLSurface s) {
    g_frames.fetch_add(1, std::memory_order_relaxed);
    return g_orig(d, s);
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

static void server_thread() {
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(38211);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(srv, (sockaddr*)&a, sizeof(a)) < 0 || listen(srv, 4) < 0) {
        LOG("server start failed");
        close(srv);
        return;
    }
    while (true) {
        int c = accept(srv, nullptr, nullptr);
        if (c < 0) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); continue; }
        char buf[512];
        recv(c, buf, sizeof(buf), 0);
        std::string body = "{\"fps\":" + std::to_string(g_fps.load()) + "}";
        std::string res = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                          "Access-Control-Allow-Origin: *\r\nCache-Control: no-store\r\n"
                          "Content-Length: " + std::to_string(body.size()) +
                          "\r\nConnection: close\r\n\r\n" + body;
        send(c, res.data(), res.size(), MSG_NOSIGNAL);
        close(c);
    }
}

static void init_thread() {
    std::this_thread::sleep_for(std::chrono::seconds(3));
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    void* sym = egl ? dlsym(egl, "eglSwapBuffers") : nullptr;
    if (!sym) { LOG("eglSwapBuffers not found"); return; }
    int r = DobbyHook(sym, (void*)hook_swap, (void**)&g_orig);
    LOG("hook result: %d", r);
}

__attribute__((constructor)) static void on_load() {
    std::thread(init_thread).detach();
    std::thread(fps_thread).detach();
    std::thread(server_thread).detach();
    LOG("aurora loaded");
}
