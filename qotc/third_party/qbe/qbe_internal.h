/*
 * QOT vendor patch: internal pipeline entry points shared between the QBE
 * CLI (main.c) and the embeddable library API (qbe_lib.c).
 */
#ifndef QBE_INTERNAL_H
#define QBE_INTERNAL_H

#include <stdio.h>
#include "all.h"

void qbe_set_output(FILE *f);
void qbe_emit_function(Fn *fn);
void qbe_emit_data(Dat *d);
void qbe_emit_dbgfile(char *fn);
void qbe_pheap_reset(void);
size_t qbe_pheap_live_count(void);

#endif
