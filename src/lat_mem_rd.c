/*
 * lat_mem_rd.c - measure memory load latency
 *
 * usage: lat_mem_rd [-P <parallelism>] [-W <warmup>] [-N <repetitions>] [-t] size-in-MB [stride ...]
 *
 * Copyright (c) 1994 Larry McVoy.  
 * Copyright (c) 2003, 2004 Carl Staelin.
 *
 * Distributed under the FSF GPL with additional restriction that results 
 * may published only if:
 * (1) the benchmark is unmodified, and
 * (2) the version in the sccsid below is included in the report.
 * Support for this development by Sun Microsystems is gratefully acknowledged.
 */
char	*id = "$Id: s.lat_mem_rd.c 1.13 98/06/30 16:13:49-07:00 lm@lm.bitmover.com $\n";

#include <stdbool.h>
#include "bench.h"
#define STRIDE  (512/sizeof(char *))
#define	LOWER	512
void	loads(size_t len, size_t range, size_t stride, 
	      int parallel, int warmup, int repetitions);
size_t	step(size_t k);
void	initialize(iter_t iterations, void* cookie);

benchmp_f	fpInit = stride_initialize;
int grain_size = 8;

int
main(int ac, char **av)
{
	int	i;
	int	c;
	int	parallel = 1;
	int	warmup = 0;
	int	repetitions = -1;
	bool jump_size = false;
	size_t	len;
	size_t	range;
	size_t	stride;
	char *usage = "[-P <parallelism>] [-W <warmup>] [-N <repetitions>] [-t] [-g <grain_size>] [-J] len [stride...]\n";

	while (( c = getopt(ac, av, "tJP:W:N:g:")) != EOF) {
		switch(c) {
		case 't':
			fpInit = thrash_initialize;
			break;
		case 'P':
			parallel = atoi(optarg);
			if (parallel <= 0) lmbench_usage(ac, av, usage);
			break;
		case 'W':
			warmup = atoi(optarg);
			break;
		case 'N':
			repetitions = atoi(optarg);
			break;
		case 'g':
			grain_size = atoi(optarg);
			if(grain_size != 8 && grain_size != 16 && grain_size != 32 && grain_size != 64 && grain_size != 128 && grain_size != 256) {
				lmbench_usage(ac, av, usage);
			}
#ifndef __aarch64__
			if (grain_size != 8) {
				fprintf(stderr, "grain size %d is only supported on aarch64\n", grain_size);
				lmbench_usage(ac, av, usage);
			}
#endif
			break;
		case 'J':
			jump_size = true;
			break;
		default:
			lmbench_usage(ac, av, usage);
			break;
		}
	}
	if (optind == ac) {
		lmbench_usage(ac, av, usage);
	}

	len = bytes(av[optind]);
	if (len <= 0) {
		lmbench_usage(ac, av, usage);
	}

	if (optind == ac - 1) {
		stride = STRIDE < grain_size ? grain_size : STRIDE;
		fprintf(stderr, "\"stride=%d\n", (int)stride);
		if (jump_size) {
			range = len;
			loads(len, range, stride, parallel, 
					warmup, repetitions);
		} else {
			for (range = LOWER; range <= len; range = step(range)) {
				loads(len, range, stride, parallel, 
					warmup, repetitions);
			}
		}
	} else {
		for (i = optind + 1; i < ac; ++i) {
			stride = atoi(av[i]);
			fprintf(stderr, "\"stride=%d\n", (int)stride);
			if (stride <= 0) {
				lmbench_usage(ac, av, usage);
			} else if (stride < grain_size) {
				fprintf(stderr, "warning: stride is smaller than grain_size\n");
			}
			if (jump_size) {
				range = len;
				loads(len, range, stride, parallel, 
				      warmup, repetitions);
			} else {
				for (range = LOWER; range <= len; range = step(range)) {
					loads(len, range, stride, parallel, 
						warmup, repetitions);
				}
			}
			fprintf(stderr, "\n");
		}
	}
	
	return(0);
}

#define ONE(p)      (p) = (char **)*(p);
#define FIVE(p)     ONE(p) ONE(p) ONE(p) ONE(p) ONE(p)
#define TEN(p)      FIVE(p) FIVE(p)
#define FIFTY(p)    TEN(p) TEN(p) TEN(p) TEN(p) TEN(p)
#define HUNDRED(p)  FIFTY(p) FIFTY(p)

void
benchmark_loads_8B(iter_t iterations, void *cookie)
{
	struct mem_state* state = (struct mem_state*)cookie;
	register char **p = (char**)state->p[0];
	register size_t i;
	register size_t count = state->len / (state->line * 100) + 1;

	while (iterations-- > 0) {
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
	}

	use_pointer((void *)p);
	state->p[0] = (char*)p;
}

#if defined(__aarch64__)
/* Multi-granularity wide loads below use aarch64 NEON ld1 instructions;
 * other architectures only support the default 8B pointer chase. */
#undef ONE
#define ONE(p)                  \
	asm volatile ( \
        "ld1 {v0.16b}, [%0]\n\t"          \
        "mov %0, v0.d[0]\n\t"             \
        : "+r"(p)                         \
        : "m" (*(const char (*)[16]) (p)) \
        : "v0"                            \
    );

void
benchmark_loads_16B(iter_t iterations, void *cookie)
{
	struct mem_state* state = (struct mem_state*)cookie;
	register char **p = (char**)state->p[0];
	register size_t i;
	register size_t count = state->len / (state->line * 100) + 1;

	while (iterations-- > 0) {
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
	}

	use_pointer((void *)p);
	state->p[0] = (char*)p;
}

#undef ONE
#define ONE(p) \
    asm volatile ( \
        "ld1 {v0.2d, v1.2d}, [%0]\n\t" /* use .2d to prevent the effect of de-interleaving */ \
        "mov %0, v0.d[0]\n\t"              \
        : "+r"(p)                          \
        : "m" (*(const char (*)[32]) (p))  \
        : "v0", "v1"                       \
    );

void
benchmark_loads_32B(iter_t iterations, void *cookie)
{
	struct mem_state* state = (struct mem_state*)cookie;
	register char **p = (char**)state->p[0];
	register size_t i;
	register size_t count = state->len / (state->line * 100) + 1;

	while (iterations-- > 0) {
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
	}

	use_pointer((void *)p);
	state->p[0] = (char*)p;
}

#undef ONE
#define ONE(p) \
    asm volatile ( \
        "ld1 {v0.2d, v1.2d, v2.2d, v3.2d}, [%0]\n\t" /* use .2d to prevent the effect of de-interleaving */ \
        "mov %0, v0.d[0]\n\t"             \
        : "+r"(p)                         \
        : "m" (*(const char (*)[64]) (p)) \
        : "v0", "v1", "v2", "v3"          \
    );

void
benchmark_loads_64B_ld1(iter_t iterations, void *cookie)
{
	struct mem_state* state = (struct mem_state*)cookie;
	register char **p = (char**)state->p[0];
	register size_t i;
	register size_t count = state->len / (state->line * 100) + 1;

	while (iterations-- > 0) {
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
	}

	use_pointer((void *)p);
	state->p[0] = (char*)p;
}

#undef ONE
#define ONE(p) \
    asm volatile ( \
        "ld1 {v0.2d, v1.2d, v2.2d, v3.2d}, [%0], #64\n\t" /* use .2d to prevent the effect of de-interleaving */ \
        "ld1 {v1.2d, v2.2d, v3.2d, v4.2d}, [%0]\n\t" \
        "mov %0, v0.d[0]\n\t"                        \
        : "+r"(p)                                    \
        : "m" (*(const char (*)[128]) (p))           \
        : "v0", "v1", "v2", "v3", "v4"               \
    );

void
benchmark_loads_128B_ld1(iter_t iterations, void *cookie)
{
	struct mem_state* state = (struct mem_state*)cookie;
	register char **p = (char**)state->p[0];
	register size_t i;
	register size_t count = state->len / (state->line * 100) + 1;

	while (iterations-- > 0) {
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
	}

	use_pointer((void *)p);
	state->p[0] = (char*)p;
}

#undef ONE
#define ONE(p) \
    asm volatile ( \
        "ld1 {v0.2d, v1.2d, v2.2d, v3.2d}, [%0], #64\n\t" /* use .2d to prevent the effect of de-interleaving */ \
        "ld1 {v1.2d, v2.2d, v3.2d, v4.2d}, [%0], #64\n\t" \
        "ld1 {v2.2d, v3.2d, v4.2d, v5.2d}, [%0], #64\n\t" \
        "ld1 {v3.2d, v4.2d, v5.2d, v6.2d}, [%0]\n\t"      \
        "mov %0, v0.d[0]\n\t"                             \
        : "+r"(p)                                         \
        : "m" (*(const char (*)[256]) (p))                \
        : "v0", "v1", "v2", "v3", "v4", "v5", "v6"        \
    );

void
benchmark_loads_256B_ld1(iter_t iterations, void *cookie)
{
	struct mem_state* state = (struct mem_state*)cookie;
	register char **p = (char**)state->p[0];
	register size_t i;
	register size_t count = state->len / (state->line * 100) + 1;

	while (iterations-- > 0) {
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
	}

	use_pointer((void *)p);
	state->p[0] = (char*)p;
}

#endif /* __aarch64__ */

void
loads(size_t len, size_t range, size_t stride, 
	int parallel, int warmup, int repetitions)
{
	double result;
	size_t count;
	struct mem_state state;

	if (range < stride) return;

	state.width = 1;
	state.len = range;
	state.maxlen = len;
	state.line = stride;
	state.pagesize = getpagesize();
	count = 100 * (state.len / (state.line * 100) + 1);

#if 0
	(*fpInit)(0, &state);
	fprintf(stderr, "loads: after init\n");
	(*benchmark_loads)(2, &state);
	fprintf(stderr, "loads: after benchmark\n");
	mem_cleanup(0, &state);
	fprintf(stderr, "loads: after cleanup\n");
	settime(1);
	save_n(1);
#else
	/*
	 * Now walk them and time it.
	 */
	benchmp_f benchmark = NULL;
	switch (grain_size) {
		case 8:
			benchmark = benchmark_loads_8B;
			break;
#if defined(__aarch64__)
		case 16:
			benchmark = benchmark_loads_16B;
			break;
		case 32:
			benchmark = benchmark_loads_32B;
			break;
		case 64:
			benchmark = benchmark_loads_64B_ld1;
			break;
		case 128:
			benchmark = benchmark_loads_128B_ld1;
			break;
		case 256:
			benchmark = benchmark_loads_256B_ld1;
			break;
#endif
		default:
			fprintf(stderr, "grain size %d not supported\n", grain_size);
			exit(1);
	}
	benchmp(fpInit, benchmark, mem_cleanup, 
		100000, parallel, warmup, repetitions, &state);
#endif

	/* We want to get to nanoseconds / load. */
	save_minimum();
	result = (1000. * (double)gettime()) / (double)(count * get_n());
	if (result == 0) { // terminate when mem creation fails
		exit(1);
	}
	fprintf(stderr, "%.5f %.3f\n", range / (1024. * 1024.), result);

}

size_t
step(size_t k)
{
	if (k < 1024) {
		k = k * 2;
        } else if (k < 4*1024) {
		k += 1024;
	} else {
		size_t s;

		for (s = 4 * 1024; s <= k; s *= 2)
			;
		k += s / 4;
	}
	return (k);
}
