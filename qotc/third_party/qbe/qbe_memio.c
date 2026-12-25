/*
 * QOT vendor: in-memory input/output streams for the embeddable QBE library.
 *
 * qbe_lib.c supplies the compiled IL as a memory buffer and receives the
 * generated assembly as a malloc'ed memory buffer -- no temp files.
 * The FILE* signatures of the upstream QBE sources are kept intact: a single
 * sentinel pointer (qbe_memfile()) selects the memory stream, every other
 * FILE* passes through to libc unchanged.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>

#include "qbe_io.h"

/* Strip the wrapper macros for the implementations below. */
#undef fprintf
#undef fputs
#undef fputc
#undef fwrite

static char qbe_mem_tag;

FILE *
qbe_memfile(void)
{
	return (FILE *)&qbe_mem_tag;
}

/* ---------------------------------------------------------------- input */
static const char *in_buf;
static size_t in_len;
static size_t in_pos;
static int in_push[16];
static int in_npush;
static int in_active;

int qbe_mem_in_active(void) { return in_active; }

void
qbe_mem_in_set(const char *src, size_t len)
{
	in_buf = src;
	in_len = src ? len : 0;
	in_pos = 0;
	in_npush = 0;
	in_active = 1;
}

void
qbe_mem_in_clear(void)
{
	in_buf = 0;
	in_len = 0;
	in_pos = 0;
	in_npush = 0;
	in_active = 0;
}

static int
mem_getc(void)
{
	if (in_npush > 0)
		return in_push[--in_npush];
	if (!in_buf || in_pos >= in_len)
		return EOF;
	return (unsigned char)in_buf[in_pos++];
}

static void
mem_ungetc(int c)
{
	if (c == EOF)
		return;
	if (in_npush < (int)(sizeof in_push / sizeof in_push[0]))
		in_push[in_npush++] = c;
}

int
qbe_fgetc(FILE *f)
{
	if (f == qbe_memfile())
		return mem_getc();
	return fgetc(f);
}

int
qbe_ungetc(int c, FILE *f)
{
	if (f == qbe_memfile()) {
		mem_ungetc(c);
		return c;
	}
	return ungetc(c, f);
}

/* Parse `_%f` / `_%lf`: the '_' was already consumed by the lexer. */
int
qbe_fscanf_float(FILE *f, int is_double, void *out)
{
	char buf[96];
	size_t n = 0;
	char *end = 0;

	if (f != qbe_memfile())
		return fscanf(f, is_double ? "_%lf" : "_%f", out);
	{
		int c0 = mem_getc();
		if (c0 != '_') {
			mem_ungetc(c0);
			return 0;
		}
	}
	/*
	 * strtod/strtof accept the same token grammar as scanf's %f / %lf for
	 * the forms QBE emits (decimal, exponent).  Copy the maximal candidate
	 * into a small buffer and parse it; push back any lookahead chars the
	 * numeric parser did not consume.
	 */
	for (;;) {
		int c = mem_getc();
		if (c == EOF)
			break;
		if ((c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-'
		    || c == 'e' || c == 'E') {
			if (n + 1 < sizeof buf) {
				buf[n++] = (char)c;
				continue;
			}
		}
		mem_ungetc(c);
		break;
	}
	if (n == 0)
		return 0;
	buf[n] = 0;
	errno = 0;
	if (is_double) {
		double v = strtod(buf, &end);
		if (end == buf)
			return 0;
		*(double *)out = v;
	} else {
		float v = strtof(buf, &end);
		if (end == buf)
			return 0;
		*(float *)out = v;
	}
	if (end) {
		size_t consumed = (size_t)(end - buf);
		for (size_t k = n; k > consumed; k--)
			mem_ungetc((unsigned char)buf[k - 1]);
	}
	return 1;
}

/* ---------------------------------------------------------------- output */
static char *out_buf;
static size_t out_len;
static size_t out_cap;

void
qbe_mem_out_reset(void)
{
	free(out_buf);
	out_buf = 0;
	out_len = 0;
	out_cap = 0;
}

const char *
qbe_mem_out_data(size_t *len)
{
	if (len)
		*len = out_len;
	return out_buf ? out_buf : "";
}

static int
mem_reserve(size_t extra)
{
	if (out_len + extra + 1 <= out_cap)
		return 1;
	size_t ncap = out_cap ? out_cap * 2 : 4096;
	while (ncap < out_len + extra + 1)
		ncap *= 2;
	char *nb = realloc(out_buf, ncap);
	if (!nb)
		return 0;
	out_buf = nb;
	out_cap = ncap;
	return 1;
}

static int
mem_append(const char *s, size_t n)
{
	if (!mem_reserve(n))
		return 0;
	memcpy(out_buf + out_len, s, n);
	out_len += n;
	out_buf[out_len] = 0;
	return 1;
}

static int
is_mem_out(FILE *f)
{
	return f == qbe_memfile();
}

int
qbe_fprintf(FILE *f, const char *fmt, ...)
{
	va_list ap, ap2;
	int n;

	if (!is_mem_out(f)) {
		va_start(ap, fmt);
		n = vfprintf(f, fmt, ap);
		va_end(ap);
		return n;
	}
	va_start(ap, fmt);
	va_copy(ap2, ap);
	n = vsnprintf(0, 0, fmt, ap);
	va_end(ap);
	if (n < 0) {
		va_end(ap2);
		return n;
	}
	char sbuf[256];
	char *tmp = sbuf;
	if ((size_t)n + 1 > sizeof sbuf) {
		tmp = malloc((size_t)n + 1);
		if (!tmp) {
			va_end(ap2);
			return -1;
		}
	}
	vsnprintf(tmp, (size_t)n + 1, fmt, ap2);
	va_end(ap2);
	if (!mem_append(tmp, (size_t)n))
		n = -1;
	if (tmp != sbuf)
		free(tmp);
	return n;
}

int
qbe_fputs(const char *s, FILE *f)
{
	if (!is_mem_out(f))
		return fputs(s, f);
	size_t n = strlen(s);
	return mem_append(s, n) ? 0 : -1;
}

int
qbe_fputc(int c, FILE *f)
{
	if (!is_mem_out(f))
		return fputc(c, f);
	char ch = (char)c;
	return mem_append(&ch, 1) ? (unsigned char)ch : EOF;
}

size_t
qbe_fwrite(const void *p, size_t sz, size_t n, FILE *f)
{
	if (!is_mem_out(f))
		return fwrite(p, sz, n, f);
	if (sz == 0 || n == 0)
		return 0;
	size_t total = sz * n;
	if (!mem_append((const char *)p, total))
		return 0;
	return n;
}
