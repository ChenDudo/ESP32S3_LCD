// Minimal freestanding test runtime. One allocation at a time, matching the test.
#include <stddef.h>
#include <stdint.h>
static uint64_t arena[8192];
static int allocated;
void *memset(void *out,int value,size_t n) {
    volatile unsigned char *p=out; while (n--) *p++=(unsigned char)value; return out;
}
void *memcpy(void *out,const void *in,size_t n) {
    unsigned char *p=out; const unsigned char *q=in; while (n--) *p++=*q++; return out;
}
void *memmove(void *out,const void *in,size_t n) {
    unsigned char *p=out; const unsigned char *q=in;
    if (p<q) { for (size_t i=0;i<n;++i) p[i]=q[i]; }
    else { while (n) { --n; p[n]=q[n]; } } return out;
}
int memcmp(const void *a,const void *b,size_t n) {
    const unsigned char *p=a,*q=b; for (size_t i=0;i<n;++i) if (p[i]!=q[i]) return p[i]<q[i]?-1:1; return 0;
}
size_t strlen(const char *s) { size_t n=0; while (s[n]) ++n; return n; }
int strcmp(const char *a,const char *b) { while (*a && *a==*b) { ++a; ++b; } return (unsigned char)*a-(unsigned char)*b; }
void *calloc(size_t n,size_t size) {
    if (allocated || !size || n>sizeof(arena)/size) return NULL;
    allocated=1; memset(arena,0,n*size); return arena;
}
void free(void *p) { if (p==arena) allocated=0; }
int puts(const char *s) { (void)s; return 0; }
