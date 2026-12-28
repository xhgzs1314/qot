/*
 * QOT vendor: I/O wrapper interface used by all QBE translation units.
 *
 * Library mode supplies memory streams instead of temporary files.  The
 * upstream emit/parse code keeps its FILE* signatures; every stdio call that
 * produces output (or reads IL) is routed through these wrappers via macros.
 * When no memory stream is active (CLI mode) each wrapper forwards to libc.
 */
#ifndef QBE_IO_H
#define QBE_IO_H

#include <stdio.h>
#include <stddef.h>

FILE *qbe_memfile(void);
int qbe_mem_in_active(void);
void qbe_mem_in_set(const char *src, size_t len);
void qbe_mem_in_clear(void);
void qbe_mem_out_reset(void);
const char *qbe_mem_out_data(size_t *len);

int qbe_fgetc(FILE *f);
int qbe_ungetc(int c, FILE *f);
/* `%f` / `%lf` after the leading '_' of s_1.5 / d_1.5 (matches scanf). */
int qbe_fscanf_float(FILE *f, int is_double, void *out);

int qbe_fprintf(FILE *f, const char *fmt, ...);
int qbe_fputs(const char *s, FILE *f);
int qbe_fputc(int c, FILE *f);
size_t qbe_fwrite(const void *p, size_t sz, size_t n, FILE *f);

#define fprintf qbe_fprintf
#define fputs qbe_fputs
#define fputc qbe_fputc
#define fwrite qbe_fwrite

#endif
