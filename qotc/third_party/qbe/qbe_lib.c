/*
 * QBE 1.3 embeddable library API + shared pipeline (QOT vendor patch).
 *
 * 这里持有原本在 main.c 里的 `Target T`、`debug[]` 与整条函数流水线
 * （qbe_emit_function），使 CLI 与库模式共用同一份 pass 序列（单一真相源）。
 * 库模式通过 setjmp/longjmp 把 err()/die() 的诊断转成返回值，不退出进程。
 */
#include <setjmp.h>
#include <stdarg.h>

#include "qbe_internal.h"
#include "qbe_lib.h"

Target T;
char debug['Z'+1] = {
	['P'] = 0, /* parsing */
	['M'] = 0, /* memory optimization */
	['N'] = 0, /* ssa construction */
	['C'] = 0, /* copy elimination */
	['G'] = 0, /* gvn/gcm */
	['K'] = 0, /* if-conversion */
	['A'] = 0, /* abi lowering */
	['I'] = 0, /* instruction selection */
	['L'] = 0, /* liveness */
	['S'] = 0, /* spilling */
	['R'] = 0, /* reg. allocation */
};

extern Target T_amd64_sysv;
extern Target T_amd64_apple;
extern Target T_amd64_win;
extern Target T_arm64;
extern Target T_arm64_apple;
extern Target T_rv64;

static FILE *lib_out;
static int lib_have_jmp;
static jmp_buf lib_jmp;
static char lib_err[1024];

int qbe_lib_mode;

void
qbe_set_output(FILE *f)
{
	lib_out = f;
}

void
qbe_emit_data(Dat *d)
{
	emitdat(d, lib_out);
	if (d->type == DEnd) {
		fputs("/* end data */\n\n", lib_out);
		freeall();
	}
}

void
qbe_emit_dbgfile(char *fn)
{
	emitdbgfile(fn, lib_out);
}

void
qbe_emit_function(Fn *fn)
{
	uint n;

	T.abi0(fn);
	fillcfg(fn);
	filluse(fn);
	promote(fn);
	filluse(fn);
	ssa(fn);
	filluse(fn);
	ssacheck(fn);
	fillalias(fn);
	loadopt(fn);
	filluse(fn);
	fillalias(fn);
	coalesce(fn);
	filluse(fn);
	filldom(fn);
	ssacheck(fn);
	gvn(fn);
	fillcfg(fn);
	simplcfg(fn);
	filluse(fn);
	filldom(fn);
	gcm(fn);
	filluse(fn);
	ssacheck(fn);
	if (T.cansel) {
		ifconvert(fn);
		fillcfg(fn);
		filluse(fn);
		filldom(fn);
		ssacheck(fn);
	}
	T.abi1(fn);
	simpl(fn);
	fillcfg(fn);
	filluse(fn);
	T.isel(fn);
	fillcfg(fn);
	filllive(fn);
	fillloop(fn);
	fillcost(fn);
	spill(fn);
	rega(fn);
	fillcfg(fn);
	simpljmp(fn);
	fillcfg(fn);
	assert(fn->rpo[0] == fn->start);
	for (n=0;; n++)
		if (n == fn->nblk-1) {
			fn->rpo[n]->link = 0;
			break;
		} else
			fn->rpo[n]->link = fn->rpo[n+1];
	T.emitfn(fn, lib_out);
	fprintf(lib_out, "/* end function %s */\n\n", fn->name);
	freeall();
}

void
qbe_lib_errv(const char *file, int line, const char *fmt, va_list ap)
{
	char msg[900];

	vsnprintf(msg, sizeof msg, fmt, ap);
	if (line > 0)
		snprintf(lib_err, sizeof lib_err, "qbe:%s:%d: %s",
			 file ? file : "?", line, msg);
	else
		snprintf(lib_err, sizeof lib_err, "qbe:%s: %s",
			 file ? file : "?", msg);
	if (qbe_lib_mode && lib_have_jmp)
		longjmp(lib_jmp, 1);
	fprintf(stderr, "%s\n", lib_err);
	abort();
}

const char *
qbe_last_error(void)
{
	return lib_err;
}

void
qbe_free(void *p)
{
	free(p);
}

static Target *
find_target(const char *name)
{
	static Target *tlist[] = {
		&T_amd64_sysv,
		&T_amd64_apple,
		&T_amd64_win,
		&T_arm64,
		&T_arm64_apple,
		&T_rv64,
		0,
	};
	Target **t;

	for (t=tlist; *t; t++)
		if (strcmp(name, (*t)->name) == 0)
			return *t;
	return 0;
}

static int
compile_fail(char *errbuf, size_t errcap, int code)
{
	if (errbuf && errcap)
		snprintf(errbuf, errcap, "%s", lib_err);
	return code;
}

int
qbe_compile_mem(const char *src, size_t len, const char *target,
                char **out_asm, size_t *out_len,
                char *errbuf, size_t errcap)
{
	Target *tg;
	FILE *mem;
	FILE *saved_out;
	int rc;

	if (out_asm)
		*out_asm = 0;
	if (out_len)
		*out_len = 0;
	if (errbuf && errcap)
		errbuf[0] = 0;
	lib_err[0] = 0;

	if (!src || !target) {
		snprintf(lib_err, sizeof lib_err, "qbe: invalid argument");
		return compile_fail(errbuf, errcap, 1);
	}
	tg = find_target(target);
	if (!tg) {
		snprintf(lib_err, sizeof lib_err, "qbe: unknown target '%s'", target);
		return compile_fail(errbuf, errcap, 1);
	}
	/* In-memory streams only: no temporary files. */
	qbe_pheap_reset();
	mem = qbe_memfile();
	qbe_mem_in_set(src, len);
	qbe_mem_out_reset();

	saved_out = lib_out;
	lib_out = mem;
	T = *tg;
	qbe_lib_mode = 1;
	lib_have_jmp = 1;
	rc = setjmp(lib_jmp);
	if (rc == 0) {
		parse(mem, "<memory>", qbe_emit_dbgfile, qbe_emit_data,
		      qbe_emit_function);
		T.emitfin(mem);
	}
	/* restore library state (also on the longjmp error path) */
	lib_have_jmp = 0;
	qbe_lib_mode = 0;
	lib_out = saved_out;
	qbe_mem_in_clear();

	if (rc != 0) {
		/* longjmp came from die()/err(); release both arena and PHeap state */
		freeall();
		qbe_pheap_reset();
		qbe_mem_out_reset();
		return compile_fail(errbuf, errcap, 1);
	} else {
		size_t n = 0;
		const char *data = qbe_mem_out_data(&n);
		char *asmtext = malloc(n + 1);
		if (!asmtext) {
			qbe_mem_out_reset();
			snprintf(lib_err, sizeof lib_err, "qbe: out of memory copying output");
			return compile_fail(errbuf, errcap, 2);
		}
		if (n)
			memcpy(asmtext, data, n);
		asmtext[n] = 0;
		qbe_mem_out_reset();
		qbe_pheap_reset();
		if (out_asm)
			*out_asm = asmtext;
		else
			free(asmtext);
		if (out_len)
			*out_len = n;
		return 0;
	}
}
