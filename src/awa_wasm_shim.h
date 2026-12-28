// Freestanding zero-libc WebAssembly runtime shim for awa-tts & awa-g2p (< 500 B WASM overhead!)
#pragma once
#include <stddef.h>
#include <stdint.h>

extern "C" {
double js_sin(double);
double js_cos(double);
double js_exp(double);
double js_log(double);
double js_log10(double);
double js_pow(double, double);
double js_floor(double);
double js_round(double);

// Simple two-region bump allocator:
//   - Persistent region (for loaded models) + Scratch region (reset on every synthesis call -> ZERO leaks!)
extern unsigned char __heap_base;
static size_t awa_heap_top = 0;
static size_t awa_mark = 0;

static void awa_heap_init() {
    if (awa_heap_top == 0) awa_heap_top = ((size_t)&__heap_base + 15u) & ~15u;
}
__attribute__((export_name("wasm_mark")))
inline void wasm_mark() { awa_heap_init(); awa_mark = awa_heap_top; }

__attribute__((export_name("wasm_reset")))
inline void wasm_reset() { awa_heap_init(); if (awa_mark) awa_heap_top = awa_mark; }

__attribute__((export_name("wasm_reset_all")))
inline void wasm_reset_all() { awa_heap_top = 0; awa_mark = 0; awa_heap_init(); }

static void* awa_malloc(size_t sz) {
    awa_heap_init();
    size_t aligned = (sz + 15u) & ~15u;
    size_t need = awa_heap_top + 16u + aligned;
    size_t cur_bytes = (size_t)__builtin_wasm_memory_size(0) * 65536u;
    if (need > cur_bytes) {
        size_t pages = (need - cur_bytes + 65535u) / 65536u;
        if (__builtin_wasm_memory_grow(0, pages) == (size_t)-1) return nullptr;
    }
    size_t* hdr = (size_t*)awa_heap_top;
    *hdr = sz;
    void* p = (void*)(awa_heap_top + 16u);
    awa_heap_top = need;
    return p;
}

static void* awa_realloc(void* old_p, size_t new_sz) {
    if (!old_p) return awa_malloc(new_sz);
    size_t old_sz = *((size_t*)((unsigned char*)old_p - 16u));
    if (new_sz <= old_sz) return old_p;
    void* np = awa_malloc(new_sz);
    if (!np) return nullptr;
    unsigned char* dst = (unsigned char*)np;
    const unsigned char* src = (const unsigned char*)old_p;
    for (size_t i = 0; i < old_sz; i++) dst[i] = src[i];
    return np;
}

static void awa_free(void*) {}

__attribute__((export_name("wasm_alloc")))
inline void* wasm_alloc(size_t n) { return awa_malloc(n); }

inline void* memset(void* p, int v, size_t n) {
    unsigned char* b = (unsigned char*)p;
    for (size_t i = 0; i < n; i++) b[i] = (unsigned char)v;
    return p;
}
inline void* memcpy(void* d, const void* s, size_t n) {
    unsigned char* db = (unsigned char*)d;
    const unsigned char* sb = (const unsigned char*)s;
    for (size_t i = 0; i < n; i++) db[i] = sb[i];
    return d;
}
inline int memcmp(const void* a, const void* b, size_t n) {
    const unsigned char *pa = (const unsigned char*)a, *pb = (const unsigned char*)b;
    for (size_t i = 0; i < n; i++) if (pa[i] != pb[i]) return (int)pa[i] - (int)pb[i];
    return 0;
}
inline int strcmp(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
} // extern "C"

namespace std {
using ::size_t; using ::memset; using ::memcpy; using ::memcmp; using ::strcmp;
inline void* malloc(size_t n) { return awa_malloc(n); }
inline void* realloc(void* p, size_t n) { return awa_realloc(p, n); }
inline void free(void* p) { awa_free(p); }
inline double sin(double x) { return js_sin(x); }
inline double cos(double x) { return js_cos(x); }
inline double exp(double x) { return js_exp(x); }
inline double log(double x) { return js_log(x); }
inline double log10(double x) { return js_log10(x); }
inline double log1p(double x) { return js_log(1.0 + x); }
inline double expm1(double x) { return js_exp(x) - 1.0; }
inline double pow(double a, double b) { return js_pow(a, b); }
inline double floor(double x) { return js_floor(x); }
inline double sqrt(double x) { return __builtin_sqrt(x); }
inline double fabs(double x) { return __builtin_fabs(x); }
inline float exp(float x) { return (float)js_exp((double)x); }
inline float log(float x) { return (float)js_log((double)x); }
inline float log1p(float x) { return (float)js_log(1.0 + (double)x); }
inline float expm1(float x) { return (float)(js_exp((double)x) - 1.0); }
inline float sqrt(float x) { return __builtin_sqrtf(x); }
inline float fabs(float x) { return __builtin_fabsf(x); }
inline int abs(int x) { return x < 0 ? -x : x; }
inline long long llround(double x) { return (long long)js_round(x); }
inline long long llround(float x) { return (long long)js_round((double)x); }
} // namespace std
