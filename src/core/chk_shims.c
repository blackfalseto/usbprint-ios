// _chk shims - the escpr2 aarch64 static lib was built against glibc with
// _FORTIFY_SOURCE; musl iOS libc doesn't have __memcpy_chk etc. Provide
// trivial passthroughs.

#include <string.h>
#include <stdio.h>
#include <stdarg.h>

void *__memcpy_chk(void *dest, const void *src, size_t len, size_t destlen)
{
    (void)destlen;
    return memcpy(dest, src, len);
}

char *__strcpy_chk(char *dest, const char *src, size_t destlen)
{
    (void)destlen;
    return strcpy(dest, src);
}

char *__stpcpy_chk(char *dest, const char *src, size_t destlen)
{
    (void)destlen;
    return stpcpy(dest, src);
}

int __sprintf_chk(char *str, int flag, size_t destlen, const char *fmt, ...)
{
    (void)flag; (void)destlen;
    va_list ap;
    va_start(ap, fmt);
    int r = vsprintf(str, fmt, ap);
    va_end(ap);
    return r;
}

int __snprintf_chk(char *str, size_t maxlen, int flag, size_t destlen, const char *fmt, ...)
{
    (void)flag; (void)destlen;
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(str, maxlen, fmt, ap);
    va_end(ap);
    return r;
}

char *__strncpy_chk(char *dest, const char *src, size_t len, size_t destlen)
{
    (void)destlen;
    return strncpy(dest, src, len);
}
