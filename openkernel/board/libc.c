/* The bare-metal stand-ins for the libc routines FreeRTOS calls.  GCC also
 * emits calls to memcpy and memset of its own accord, so these have to exist
 * under their real names. */
#include <stddef.h>

void *memcpy(void *d, const void *s, size_t n)
{
	char *p = d;
	const char *q = s;
	while (n--) *p++ = *q++;
	return d;
}

void *memset(void *d, int c, size_t n)
{
	char *p = d;
	while (n--) *p++ = (char)c;
	return d;
}

int memcmp(const void *a, const void *b, size_t n)
{
	const unsigned char *p = a, *q = b;
	while (n--) { if (*p != *q) return *p - *q; p++; q++; }
	return 0;
}

char *strcpy(char *d, const char *s)
{
	char *p = d;
	while ((*p++ = *s++)) { }
	return d;
}

size_t strlen(const char *s)
{
	const char *p = s;
	while (*p) p++;
	return (size_t)(p - s);
}

int strncmp(const char *a, const char *b, size_t n)
{
	while (n-- && *a && *a == *b) { a++; b++; }
	return n == (size_t)-1 ? 0 : (unsigned char)*a - (unsigned char)*b;
}

/* GCC emits a call to abort() where it decides control cannot carry on. */
void abort(void)
{
	for (;;) { }
}
