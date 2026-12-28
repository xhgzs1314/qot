/* CLI wrapper over QBE embedded library: compile <target> <in.ssa> <out.s>.
 * Also supports `--text <target> <il-text>` printing asm to stdout and
 * `--err <target> <il-text>` expecting failure (exit 2, error to stderr).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../third_party/qbe/qbe_lib.h"

#if defined(_WIN32)
#define QBE_PROBE_TARGET "amd64_win"
#define QBE_PROBE_FN_MARK ".seh_proc ok"
#else
#define QBE_PROBE_TARGET "amd64_sysv"
#define QBE_PROBE_FN_MARK ".cfi_startproc"
#endif

static char *
read_file(const char *path, size_t *plen)
{
	FILE *f = fopen(path, "rb");
	long n;
	char *buf;
	if (!f)
		return 0;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n < 0) {
		fclose(f);
		return 0;
	}
	buf = malloc((size_t)n + 1);
	if (!buf) {
		fclose(f);
		return 0;
	}
	if (n && fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		fclose(f);
		return 0;
	}
	buf[n] = 0;
	fclose(f);
	*plen = (size_t)n;
	return buf;
}

int
main(int argc, char **argv)
{
	char err[1024];
	char *src, *asmtext = 0;
	size_t len = 0, outlen = 0;
	int rc;

	if (argc >= 2 && strcmp(argv[1], "--pheap") == 0) {
		/* Repeated bad/good compiles must leave no PHeap allocations behind. */
		const char *bad = "function w $f(type :bad {";
		const char *good =
		    "type :T = { w, d }\n"
		    "export function w $ok(w %a) {\n"
		    "@start\n"
		    "\t%b =w add %a, 1\n"
		    "\tret %b\n"
		    "}\n";
		int i;
		for (i = 0; i < 200; i++) {
			rc = qbe_compile_mem(bad, strlen(bad), QBE_PROBE_TARGET,
			                     &asmtext, &outlen, err, sizeof err);
			if (rc == 0 || qbe_pheap_live_count() != 0) {
				fprintf(stderr, "pheap: bad IL left live=%u\n",
				        (unsigned)qbe_pheap_live_count());
				return 1;
			}
			rc = qbe_compile_mem(good, strlen(good), QBE_PROBE_TARGET,
			                     &asmtext, &outlen, err, sizeof err);
			if (rc != 0 || !asmtext || qbe_pheap_live_count() != 0) {
				fprintf(stderr, "pheap: good IL left live=%u err=%s\n",
				        (unsigned)qbe_pheap_live_count(), err);
				if (asmtext) qbe_free(asmtext);
				return 2;
			}
			qbe_free(asmtext);
			asmtext = 0;
		}
		printf("PASS library PHeap cleanup: 200 bad + 200 good, live=0\n");
		return 0;
	}
	if (argc >= 2 && strcmp(argv[1], "--recover") == 0) {
		/* bad IL -> error, then good IL in the SAME process must succeed */
		const char *bad = "function w $f( {";
		const char *good =
		    "export function w $ok(w %a) {\n"
		    "@start\n"
		    "\t%b =w add %a, 1\n"
		    "\tret %b\n"
		    "}\n";
		rc = qbe_compile_mem(bad, strlen(bad), QBE_PROBE_TARGET,
		                     &asmtext, &outlen, err, sizeof err);
		if (rc == 0) {
			fprintf(stderr, "recover: bad IL unexpectedly compiled\n");
			return 1;
		}
		rc = qbe_compile_mem(good, strlen(good), QBE_PROBE_TARGET,
		                     &asmtext, &outlen, err, sizeof err);
		if (rc != 0 || !asmtext || !strstr(asmtext, QBE_PROBE_FN_MARK)) {
			fprintf(stderr, "recover: good IL failed after error: %s\n", err);
			if (asmtext) qbe_free(asmtext);
			return 2;
		}
		qbe_free(asmtext);
		printf("PASS library error recovery after longjmp\n");
		return 0;
	}
	if (argc >= 4 && strcmp(argv[1], "--text") == 0) {
		rc = qbe_compile_mem(argv[3], strlen(argv[3]), argv[2],
		                     &asmtext, &outlen, err, sizeof err);
		if (rc != 0) {
			fprintf(stderr, "ERR(%d): %s\n", rc, err);
			return 2;
		}
		fwrite(asmtext, 1, outlen, stdout);
		qbe_free(asmtext);
		return 0;
	}
	if (argc >= 4 && strcmp(argv[1], "--err") == 0) {
		rc = qbe_compile_mem(argv[3], strlen(argv[3]), argv[2],
		                     &asmtext, &outlen, err, sizeof err);
		if (rc == 0) {
			fprintf(stderr, "UNEXPECTED OK\n");
			qbe_free(asmtext);
			return 3;
		}
		fprintf(stderr, "%s\n", err);
		if (!err[0] || !strstr(err, "qbe:")) {
			fprintf(stderr, "EMPTY/INVALID ERROR\n");
			return 4;
		}
		if (strcmp(qbe_last_error(), err) != 0) {
			fprintf(stderr, "LAST_ERROR MISMATCH\n");
			return 5;
		}
		return 0;
	}
	if (argc != 4) {
		fprintf(stderr, "usage: qbe_lib_probe <target> <in.ssa> <out.s>\n");
		return 1;
	}
	src = read_file(argv[2], &len);
	if (!src) {
		fprintf(stderr, "cannot read %s\n", argv[2]);
		return 1;
	}
	rc = qbe_compile_mem(src, len, argv[1], &asmtext, &outlen, err, sizeof err);
	free(src);
	if (rc != 0) {
		fprintf(stderr, "ERR(%d): %s\n", rc, err);
		return 2;
	}
	{
		FILE *o = fopen(argv[3], "wb");
		if (!o) {
			fprintf(stderr, "cannot write %s\n", argv[3]);
			qbe_free(asmtext);
			return 1;
		}
		fwrite(asmtext, 1, outlen, o);
		fclose(o);
	}
	qbe_free(asmtext);
	return 0;
}
