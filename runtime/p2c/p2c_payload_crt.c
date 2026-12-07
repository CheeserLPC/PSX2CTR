/*
 * Self-contained mini-libc & runner-import bridges for .p2c payloads.
 * Linked statically into game.p2c and hooks.p2c (-nostdlib) so payloads
 * have zero dependency on newlib (_impure_ptr / TLS / _sbrk).
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Runner import stubs defined in p2c_stubs.S */
extern void  *p2c_imp_malloc(size_t size);
extern void  *p2c_imp_calloc(size_t nmemb, size_t size);
extern void  *p2c_imp_realloc(void *ptr, size_t size);
extern void   p2c_imp_free(void *ptr);
extern void  *p2c_imp_fopen(const char *path, const char *mode);
extern int    p2c_imp_fclose(void *fp);
extern size_t p2c_imp_fread(void *ptr, size_t size, size_t nmemb, void *fp);
extern size_t p2c_imp_fwrite(const void *ptr, size_t size, size_t nmemb, void *fp);
extern int    p2c_imp_fseek(void *fp, long offset, int whence);
extern long   p2c_imp_ftell(void *fp);
extern int    p2c_imp_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);

/* Pure memory / string helpers (no indirection, compiled with -fno-builtin) */

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if ((((uintptr_t)d | (uintptr_t)s) & 3u) == 0u) {
        while (n >= 4u) {
            *(uint32_t *)d = *(const uint32_t *)s;
            d += 4; s += 4; n -= 4;
        }
    }
    while (n--) *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || n == 0) return dst;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else {
        d += n; s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    uint8_t v = (uint8_t)c;
    if (((uintptr_t)d & 3u) == 0u && n >= 4u) {
        uint32_t w = (uint32_t)v | ((uint32_t)v << 8) | ((uint32_t)v << 16) | ((uint32_t)v << 24);
        while (n >= 4u) {
            *(uint32_t *)d = w;
            d += 4; n -= 4;
        }
    }
    while (n--) *d++ = v;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    while (n--) {
        if (*pa != *pb) return (int)*pa - (int)*pb;
        pa++; pb++;
    }
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n] != '\0') n++;
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a && (*a == *b)) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    while (n-- > 0) {
        if (*a != *b) return (int)(unsigned char)*a - (int)(unsigned char)*b;
        if (*a == '\0') return 0;
        a++; b++;
    }
    return 0;
}

/* Stateful libc bridges into Runner's newlib heap / devoptab */

void *malloc(size_t size) { return p2c_imp_malloc(size); }
void *calloc(size_t nmemb, size_t size) { return p2c_imp_calloc(nmemb, size); }
void *realloc(void *ptr, size_t size) { return p2c_imp_realloc(ptr, size); }
void  free(void *ptr) { p2c_imp_free(ptr); }

FILE *fopen(const char *path, const char *mode) { return (FILE *)p2c_imp_fopen(path, mode); }
int   fclose(FILE *fp) { return p2c_imp_fclose((void *)fp); }
size_t fread(void *ptr, size_t size, size_t nmemb, FILE *fp) { return p2c_imp_fread(ptr, size, nmemb, (void *)fp); }
size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *fp) { return p2c_imp_fwrite(ptr, size, nmemb, (void *)fp); }
int   fseek(FILE *fp, long offset, int whence) { return p2c_imp_fseek((void *)fp, offset, whence); }
long  ftell(FILE *fp) { return p2c_imp_ftell((void *)fp); }

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
    return p2c_imp_vsnprintf(buf, size, fmt, ap);
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = p2c_imp_vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return r;
}

/* Pure single-precision math helpers (ARMv6K VFP) so hooks don't pull libm/newlib errno */

float floorf(float x) {
    if (x != x) return x; /* NaN */
    if (x >= 8388608.0f || x <= -8388608.0f) return x;
    int32_t i = (int32_t)x;
    float f = (float)i;
    return (x < f) ? (f - 1.0f) : f;
}

float ceilf(float x) {
    if (x != x) return x;
    if (x >= 8388608.0f || x <= -8388608.0f) return x;
    int32_t i = (int32_t)x;
    float f = (float)i;
    return (x > f) ? (f + 1.0f) : f;
}

float sqrtf(float x) {
    if (x <= 0.0f) return 0.0f;
    float r;
    __asm__("vsqrt.f32 %0, %1" : "=t"(r) : "t"(x));
    return r;
}
