/*
 * lat_mem_rd_ub.c - measure memory load latency
 *
 * usage: lat_mem_rd_ub [-P <parallelism>] [-W <warmup>] [-N <repetitions>]
 *                        [-s] [-m <memory_flag>] [-T <target_node_or_slot>]
 *                        [-H <target_hostname>] [-k <target_socket>] [-u <target_numa>]
 *                        [-p <target_port>] [-g <grain_size>] [-t] [-J]
 *                        size-in-MB [stride ...]
 *
 * Based on the original lmbench lat_mem_rd.c.
 *
 * Copyright (c) 1994 Larry McVoy.  
 * Copyright (c) 2003, 2004 Carl Staelin.
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 *
 * Distributed under the FSF GPL with additional restriction that results 
 * may published only if:
 * (1) the benchmark is unmodified, and
 * (2) the version in the sccsid below is included in the report.
 * Support for this development by Sun Microsystems is gratefully acknowledged.
 */
char	*id = "$Id: s.lat_mem_rd.c 1.13 98/06/30 16:13:49-07:00 lm@lm.bitmover.com $\n";

#include "bench.h"
#include "lib_mem_ub.h"
#define STRIDE  (512/sizeof(char *))
#define	LOWER	512

void	loads(size_t len, size_t range, size_t stride, 
	      int parallel, int warmup, int repetitions);
size_t	step(size_t k);
void	initialize(iter_t iterations, void* cookie);

benchmp_f	fpInit = ub_stride_initialize;
int grain_size = GRAIN_SIZE_8B;
bool jump_size = false;

static inline void cc_set_ownership(struct mem_state *state, int prot)
{
	if (!is_cc_shm || !jump_size) return;
	ub_set_ownership(state->shm_name_buf, state->base, state->maxlen + state->pagesize, prot);
}

int
main(int ac, char **av)
{
	int	i;
	int	c;
	int	parallel = 1;
	int	warmup = 0;
	int	repetitions = -1;
	bool verbose = false;
	size_t	len;
	size_t	range;
	size_t	stride;
	char *usage = "[-P <parallelism>] [-W <warmup>] [-N <repetitions>]"
	              " [-m <in {0, 2, 6, 8, 12, 32, 34, 38, 40, 44, 64}>]"
	              " [-s] [-T <target_node or target_slot>]"
	              " [-H <target_hostname>]"
	              " [-k <target_socket>] [-u <target_numa>]"
	              " [-p <target_port>] [-t] [-g <grain_size>] [-J]"
	              " len [stride...]\n"
	              "Example (borrow):  lat_mem_rd_ub -P 1 -N 3 -W 3 -m 32 -T 2 -k 0 -u 0 -p 1 -g 8 -t -J 1G 64\n"
	              "Example (shared):  lat_mem_rd_ub -P 1 -N 3 -W 3 -s -m 8 -H node1 -g 64 -t -J 1G 64\n";

	while (( c = getopt(ac, av, "svtJP:W:N:T:m:g:k:u:p:H:")) != EOF) {
		switch(c) {
		case 't':
			fpInit = ub_thrash_initialize;
			break;
		case 's':
			shared_flag = true;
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
		case 'T':
			target_node = atoi(optarg);
			target_slot = atoi(optarg);
			if (target_node >= MAX_HOST_NUM) lmbench_usage(ac, av, usage);
			break;
		case 'H':
			target_hostname = optarg;
			break;
		case 'k':
			target_socket = atoi(optarg);
			if (target_socket >= MAX_SOCKET_NUM) lmbench_usage(ac, av, usage);
			break;
		case 'u':
			target_numa = atoi(optarg);
			break;
		case 'p':
			target_port = atoi(optarg);
			if (target_port >= MAX_PORT) lmbench_usage(ac, av, usage);
			break;
        case 'm':
            open_flag = atoi(optarg);
			break;
		case 'g':
			grain_size = atoi(optarg);
			if (grain_size != GRAIN_SIZE_8B && grain_size != GRAIN_SIZE_16B && grain_size != GRAIN_SIZE_32B 
				&& grain_size != GRAIN_SIZE_64B && grain_size != GRAIN_SIZE_128B && grain_size != GRAIN_SIZE_256B) {
				lmbench_usage(ac, av, usage);
			}
			break;
		case 'J':
			jump_size = true;
			break;
		case 'v':
			verbose = true;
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

	if (shared_flag) {
		// check flag
		bool is_valid = false;
		for (size_t i = 0; i < sizeof(valid_flag_share)/sizeof(valid_flag_share[0]); i++) {
			if (open_flag == valid_flag_share[i]) {
				is_valid = true;
				break;
			}
		}
		if (!is_valid) {
			lmbench_usage(ac, av, usage);
		}
		if (target_node != TARGET_UNSET_SIZE) {
			if (target_hostname != NULL || target_socket != TARGET_UNSET_UINT32 || target_numa != TARGET_UNSET_UINT32 || target_port != TARGET_UNSET_UINT32) {
				printf("Error: -T cannot be used with -H/-k/-u/-p\n");
				lmbench_usage(ac, av, usage);
			}
		} else if (target_hostname == NULL) {
			if (target_socket != TARGET_UNSET_UINT32 || target_numa != TARGET_UNSET_UINT32 || target_port != TARGET_UNSET_UINT32) {
				printf("Error: -k/-u/-p must be used with -H\n");
			} else {
				printf("Error: shared memory requires -T or -H\n");
			}
			lmbench_usage(ac, av, usage);
		} else if (target_port != TARGET_UNSET_UINT32 &&
		           target_socket == TARGET_UNSET_UINT32 && target_numa == TARGET_UNSET_UINT32) {
			printf("Error: -p must be used with -k or -u\n");
			lmbench_usage(ac, av, usage);
		}
	} else {
		// check flag
		bool is_valid = false;
		for (size_t i = 0; i < sizeof(valid_flag_lease)/sizeof(valid_flag_lease[0]); i++) {
			if (open_flag == valid_flag_lease[i]) {
				is_valid = true;
				break;
			}
		}
		if (!is_valid) {
			lmbench_usage(ac, av, usage);
		}
		if (target_hostname != NULL) {
			printf("Error: -H is only for shared memory\n");
			lmbench_usage(ac, av, usage);
		}
		bool has_any = (target_slot != TARGET_UNSET_UINT32 || target_socket != TARGET_UNSET_UINT32 || target_numa != TARGET_UNSET_UINT32 || target_port != TARGET_UNSET_UINT32);
		bool has_all = (target_slot != TARGET_UNSET_UINT32 && target_socket != TARGET_UNSET_UINT32 && target_numa != TARGET_UNSET_UINT32 && target_port != TARGET_UNSET_UINT32);
		if (has_any && !has_all) {
			printf("Error: when specifying location, must provide all: -T target_slot, -k, -u, -p\n");
			lmbench_usage(ac, av, usage);
		}
	}

	if (ub_set_log(verbose)) {
		exit(1);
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
		cc_set_ownership(state, PROT_READ);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state, PROT_NONE);
	}

	use_pointer((void *)p);
	state->p[0] = (char*)p;
}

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
		cc_set_ownership(state, PROT_READ);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state, PROT_NONE);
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
		cc_set_ownership(state, PROT_READ);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state, PROT_NONE);
	}

	use_pointer((void *)p);
	state->p[0] = (char*)p;
}

#undef ONE
#define ONE(p) \
    asm volatile ( \
        "LD64B X4, [%0]\n\t"              \
        "mov %0, x4\n\t"                  \
        : "+r"(p)                         \
        : "m" (*(const char (*)[64]) (p)) \
        : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11" \
    );

void
benchmark_loads_64B(iter_t iterations, void *cookie)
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
		cc_set_ownership(state, PROT_READ);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state, PROT_NONE);
	}

	use_pointer((void *)p);
	state->p[0] = (char*)p;
}

#undef ONE
#define ONE(p) \
    asm volatile ( \
        "LD64B X2, [%0]\n\t"               \
		"add %0, %0, #64\n\t"              \
        "LD64B X10, [%0]\n\t"              \
        "mov %0, x2\n\t"                   \
        : "+r"(p)                          \
        : "m" (*(const char (*)[128]) (p)) \
        : "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17" \
    );

void
benchmark_loads_128B(iter_t iterations, void *cookie)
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
		cc_set_ownership(state, PROT_READ);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state, PROT_NONE);
	}

	use_pointer((void *)p);
	state->p[0] = (char*)p;
}

#undef ONE
#define ONE(p) \
    asm volatile ( \
        "LD64B X2, [%0]\n\t"  \
		"add %0, %0, #64\n\t" \
        "LD64B X4, [%0]\n\t"  \
		"add %0, %0, #64\n\t" \
        "LD64B X6, [%0]\n\t"  \
		"add %0, %0, #64\n\t" \
        "LD64B X8, [%0]\n\t"  \
        "mov %0, x2\n\t"      \
        : "+r"(p)             \
        : "m" (*(const char (*)[256]) (p)) \
        : "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15" \
    );

void
benchmark_loads_256B(iter_t iterations, void *cookie)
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
		cc_set_ownership(state, PROT_READ);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state, PROT_NONE);
	}

	use_pointer((void *)p);
	state->p[0] = (char*)p;
}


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
	ub_mem_cleanup(0, &state);
	fprintf(stderr, "loads: after cleanup\n");
	settime(1);
	save_n(1);
#else
	/*
	 * Now walk them and time it.
	 */
	benchmp_f benchmark = NULL;
	const bool cc_mode = (shared_flag == false || (open_flag & (UBSM_FLAG_NONCACHE | UBSM_FLAG_ONLY_IMPORT_NONCACHE)) == 0);
	switch (grain_size) {
		case GRAIN_SIZE_8B:
			benchmark = benchmark_loads_8B;
			break;
		case GRAIN_SIZE_16B:
			benchmark = benchmark_loads_16B;
			break;
		case GRAIN_SIZE_32B:
			benchmark = benchmark_loads_32B;
			break;
		case GRAIN_SIZE_64B:
			benchmark = cc_mode? benchmark_loads_64B_ld1 : benchmark_loads_64B;
			break;
		case GRAIN_SIZE_128B:
			benchmark = cc_mode? benchmark_loads_128B_ld1 : benchmark_loads_128B;
			break;
		case GRAIN_SIZE_256B:
			benchmark = cc_mode? benchmark_loads_256B_ld1 : benchmark_loads_256B;
			break;
		default:
			fprintf(stderr, "grain size %d not supported\n", grain_size);
			exit(1);
	}
	benchmp(fpInit, benchmark, ub_mem_cleanup, 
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
