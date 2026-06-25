/*
 * lat_mem_wr_ub.c - measure memory store latency via
 *   (local pointer-chase + remote store + DSB) minus (local pointer-chase + DSB)
 *
 * usage: lat_mem_wr_ub [-P <parallelism>] [-W <warmup>] [-N <repetitions>]
 *                        [-s] [-m <memory_flag>] [-T <target_node_or_slot>]
 *                        [-H <target_hostname>] [-k <target_socket>] [-u <target_numa>]
 *                        [-p <target_port>] [-g <grain_size>] [-J]
 *                        size-in-MB [stride ...]
 *
 * Based on lat_mem_rd_ub.c.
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
char	*id = "$Id: s.lat_mem_wr_ub.c 1.1 26/06/17 lm@lm.bitmover.com $\n";

#include "bench.h"
#include "lib_mem_ub.h"
#define STRIDE  (512/sizeof(char *))
#define	LOWER	512

void	stores(size_t len, size_t range, size_t stride,
	      int parallel, int warmup, int repetitions);
size_t	step(size_t k);

bool thrash = false;
int grain_size = GRAIN_SIZE_8B;
bool jump_size = false;

static inline void cc_set_ownership(struct mem_state_wr *state_wr, int prot)
{
	if (!is_cc_shm || !jump_size) return;
	ub_set_ownership(state_wr->write_shm_name_buf, state_wr->write_base, state_wr->write_own_len, prot);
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
	              " [-m <in {0, 2, 6, 8, 12, 32, 40, 44, 64}>]"
	              " [-s] [-T <target_node or target_slot>]"
	              " [-H <target_hostname>]"
	              " [-k <target_socket>] [-u <target_numa>]"
	              " [-p <target_port>] [-g <grain_size>] [-J]"
	              " len [stride...]\n"
	              "Per-step = local_chase + remote_write + DSB. Write = (write_result - baseline_result).\n"
	              "Example (borrow):  lat_mem_wr_ub -P 1 -N 3 -W 3 -m 32 -T 2 -k 0 -u 0 -p 1 -g 64 1G\n"
	              "Example (shared):  lat_mem_wr_ub -P 1 -N 3 -W 3 -s -m 8 -T 1 -g 64 1G\n";

	while (( c = getopt(ac, av, "svtJP:W:N:T:m:g:k:u:p:H:")) != EOF) {
		switch(c) {
		case 't':
			thrash = true;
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
			if (target_node < 0 || target_node > MAX_HOST_NUM) lmbench_usage(ac, av, usage);
			break;
		case 'H':
			target_hostname = optarg;
			break;
		case 'k':
			target_socket = atoi(optarg);
			if (target_socket < 0 || target_socket > 1) lmbench_usage(ac, av, usage);
			break;
		case 'u':
			target_numa = atoi(optarg);
			break;
		case 'p':
			target_port = atoi(optarg);
			if (target_port < 0 || target_port > MAX_PORT) lmbench_usage(ac, av, usage);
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
		} else if (target_hostname != NULL) {
			if (target_socket == TARGET_UNSET_UINT32 || target_numa == TARGET_UNSET_UINT32 || target_port == TARGET_UNSET_UINT32) {
				printf("Error: when using -H, must specify -k, -u, -p\n");
				lmbench_usage(ac, av, usage);
			}
		} else {
			printf("Error: shared memory requires either -T or -H with -k/-u/-p\n");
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
			stores(len, range, stride, parallel, 
					warmup, repetitions);
		} else {
			for (range = LOWER; range <= len; range = step(range)) {
				stores(len, range, stride, parallel, 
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
				stores(len, range, stride, parallel, 
				      warmup, repetitions);
			} else {
				for (range = LOWER; range <= len; range = step(range)) {
					stores(len, range, stride, parallel, 
						warmup, repetitions);
				}
			}
			fprintf(stderr, "\n");
		}
	}
	
	return(0);
}

#define ONE(p) (p) = (char **)*(p); \
	asm volatile(      \
		"dsb sy\n\t"   \
		: : : "memory" \
	);
#define FIVE(p)     ONE(p) ONE(p) ONE(p) ONE(p) ONE(p)
#define TEN(p)      FIVE(p) FIVE(p)
#define FIFTY(p)    TEN(p) TEN(p) TEN(p) TEN(p) TEN(p)
#define HUNDRED(p)  FIFTY(p) FIFTY(p)

void
baseline_loads_8B(iter_t iterations, void *cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;
	register char **p = (char**)state_wr->ms.p[0];
	register size_t i;
	register size_t count = state_wr->ms.len / (state_wr->ms.line * 100) + 1;

	while (iterations-- > 0) {
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
	}

	use_pointer((void *)p);
	state_wr->ms.p[0] = (char*)p;
}

#undef ONE
#define ONE(p) (p) = (char **)*(p); *((char**)((char*)(p) + wr_off)) = (char*)1; \
	asm volatile(      \
		"dsb sy\n\t"   \
		: : : "memory" \
	);

void
benchmark_stores_8B(iter_t iterations, void *cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;
	register char **p = (char**)state_wr->ms.p[0];
	register ptrdiff_t wr_off = state_wr->write_offset;
	register size_t i;
	register size_t count = state_wr->ms.len / (state_wr->ms.line * 100) + 1;

	while (iterations-- > 0) {
		cc_set_ownership(state_wr, PROT_READ | PROT_WRITE);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state_wr, PROT_READ);
	}

	use_pointer((void *)p);
	state_wr->ms.p[0] = (char*)p;
}

#undef ONE
#define ONE(p) (p) = (char **)*(p); \
	asm volatile( \
		"add x16, %[p], %[wr_off]\n\t" \
		"st1 {v0.16b}, [x16]\n\t" \
		"dsb sy\n\t"   \
		: [p] "+r"(p) \
		: [wr_off] "r"(wr_off) \
		: "x16", "memory" \
	);

void
benchmark_stores_16B(iter_t iterations, void *cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;
	register char **p = (char**)state_wr->ms.p[0];
	register ptrdiff_t wr_off = state_wr->write_offset;
	register size_t i;
	register size_t count = state_wr->ms.len / (state_wr->ms.line * 100) + 1;

	while (iterations-- > 0) {
		cc_set_ownership(state_wr, PROT_READ | PROT_WRITE);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state_wr, PROT_READ);
	}

	use_pointer((void *)p);
	state_wr->ms.p[0] = (char*)p;
}

#undef ONE
#define ONE(p) (p) = (char **)*(p); \
	asm volatile( \
		"add x16, %[p], %[wr_off]\n\t" \
        "st1 {v0.2d, v1.2d}, [x16]\n\t" \
		"dsb sy\n\t"  \
		: [p] "+r"(p) \
		: [wr_off] "r"(wr_off)  \
		: "x16", "memory" \
	);

void
benchmark_stores_32B(iter_t iterations, void *cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;
	register char **p = (char**)state_wr->ms.p[0];
	register ptrdiff_t wr_off = state_wr->write_offset;
	register size_t i;
	register size_t count = state_wr->ms.len / (state_wr->ms.line * 100) + 1;

	while (iterations-- > 0) {
		cc_set_ownership(state_wr, PROT_READ | PROT_WRITE);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state_wr, PROT_READ);
	}

	use_pointer((void *)p);
	state_wr->ms.p[0] = (char*)p;
}

#undef ONE
#define ONE(p) (p) = (char **)*(p); \
	asm volatile( \
		"add x16, %[p], %[wr_off]\n\t" \
		"ST64B x4, [x16]\n\t" \
		"dsb sy\n\t" \
		: [p] "+r"(p) \
		: [wr_off] "r"(wr_off) \
		: "x16", "memory" \
	);

void
benchmark_stores_64B(iter_t iterations, void *cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;
	register char **p = (char**)state_wr->ms.p[0];
	register ptrdiff_t wr_off = state_wr->write_offset;
	register size_t i;
	register size_t count = state_wr->ms.len / (state_wr->ms.line * 100) + 1;

	while (iterations-- > 0) {
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
	}

	use_pointer((void *)p);
	state_wr->ms.p[0] = (char*)p;
}

#undef ONE
#define ONE(p) (p) = (char **)*(p); \
	asm volatile( \
		"add x16, %[p], %[wr_off]\n\t" \
		"st1 {v0.2d, v1.2d, v2.2d, v3.2d}, [x16]\n\t" \
		"dsb sy\n\t" \
		: [p] "+r"(p) \
		: [wr_off] "r"(wr_off) \
		: "x16", "memory" \
	);

void
benchmark_stores_64B_st1(iter_t iterations, void *cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;
	register char **p = (char**)state_wr->ms.p[0];
	register ptrdiff_t wr_off = state_wr->write_offset;
	register size_t i;
	register size_t count = state_wr->ms.len / (state_wr->ms.line * 100) + 1;

	while (iterations-- > 0) {
		cc_set_ownership(state_wr, PROT_READ | PROT_WRITE);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state_wr, PROT_READ);
	}

	use_pointer((void *)p);
	state_wr->ms.p[0] = (char*)p;
}

#undef ONE
#define ONE(p) (p) = (char **)*(p); \
	asm volatile( \
		"add x16, %[p], %[wr_off]\n\t" \
		"ST64B x4, [x16]\n\t" \
		"add x16, x16, #64\n\t" \
		"ST64B x4, [x16]\n\t" \
		"dsb sy\n\t" \
		: [p] "+r"(p) \
		: [wr_off] "r"(wr_off) \
		: "x16", "memory" \
	);

void
benchmark_stores_128B(iter_t iterations, void *cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;
	register char **p = (char**)state_wr->ms.p[0];
	register ptrdiff_t wr_off = state_wr->write_offset;
	register size_t i;
	register size_t count = state_wr->ms.len / (state_wr->ms.line * 100) + 1;

	while (iterations-- > 0) {
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
	}

	use_pointer((void *)p);
	state_wr->ms.p[0] = (char*)p;
}

#undef ONE
#define ONE(p) (p) = (char **)*(p); \
	asm volatile( \
		"add x16, %[p], %[wr_off]\n\t" \
		"st1 {v0.2d, v1.2d, v2.2d, v3.2d}, [x16], #64\n\t" \
		"st1 {v0.2d, v1.2d, v2.2d, v3.2d}, [x16]\n\t" \
		"dsb sy\n\t" \
		: [p] "+r"(p) \
		: [wr_off] "r"(wr_off) \
		: "x16", "memory" \
	);

void
benchmark_stores_128B_st1(iter_t iterations, void *cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;
	register char **p = (char**)state_wr->ms.p[0];
	register ptrdiff_t wr_off = state_wr->write_offset;
	register size_t i;
	register size_t count = state_wr->ms.len / (state_wr->ms.line * 100) + 1;

	while (iterations-- > 0) {
		cc_set_ownership(state_wr, PROT_READ | PROT_WRITE);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state_wr, PROT_READ);
	}

	use_pointer((void *)p);
	state_wr->ms.p[0] = (char*)p;
}

#undef ONE
#define ONE(p) (p) = (char **)*(p); \
	asm volatile( \
		"add x16, %[p], %[wr_off]\n\t" \
		"ST64B x4, [x16]\n\t" \
		"add x16, x16, #64\n\t" \
		"ST64B x4, [x16]\n\t" \
		"add x16, x16, #64\n\t" \
		"ST64B x4, [x16]\n\t" \
		"add x16, x16, #64\n\t" \
		"ST64B x4, [x16]\n\t" \
		"dsb sy\n\t" \
		: [p] "+r"(p) \
		: [wr_off] "r"(wr_off) \
		: "x16", "memory" \
	);

void
benchmark_stores_256B(iter_t iterations, void *cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;
	register char **p = (char**)state_wr->ms.p[0];
	register ptrdiff_t wr_off = state_wr->write_offset;
	register size_t i;
	register size_t count = state_wr->ms.len / (state_wr->ms.line * 100) + 1;

	while (iterations-- > 0) {
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
	}

	use_pointer((void *)p);
	state_wr->ms.p[0] = (char*)p;
}

#undef ONE
#define ONE(p) (p) = (char **)*(p); \
	asm volatile( \
		"add x16, %[p], %[wr_off]\n\t" \
		"st1 {v0.2d, v1.2d, v2.2d, v3.2d}, [x16], #64\n\t" \
		"st1 {v0.2d, v1.2d, v2.2d, v3.2d}, [x16], #64\n\t" \
		"st1 {v0.2d, v1.2d, v2.2d, v3.2d}, [x16], #64\n\t" \
		"st1 {v0.2d, v1.2d, v2.2d, v3.2d}, [x16]\n\t" \
		"dsb sy\n\t" \
		: [p] "+r"(p) \
		: [wr_off] "r"(wr_off) \
		: "x16", "memory" \
	);

void
benchmark_stores_256B_st1(iter_t iterations, void *cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;
	register char **p = (char**)state_wr->ms.p[0];
	register ptrdiff_t wr_off = state_wr->write_offset;
	register size_t i;
	register size_t count = state_wr->ms.len / (state_wr->ms.line * 100) + 1;

	while (iterations-- > 0) {
		cc_set_ownership(state_wr, PROT_READ | PROT_WRITE);
		for (i = 0; i < count; ++i) {
			HUNDRED(p);
		}
		cc_set_ownership(state_wr, PROT_READ);
	}

	use_pointer((void *)p);
	state_wr->ms.p[0] = (char*)p;
}

void
stores(size_t len, size_t range, size_t stride,
	int parallel, int warmup, int repetitions)
{
	double write_result, baseline_result, result;
	size_t count;
	struct mem_state_wr state_wr;

	if (range < stride) return;

	state_wr.ms.width = 1;
	state_wr.ms.len = range;
	state_wr.ms.maxlen = len;
	state_wr.ms.line = stride;
	state_wr.ms.pagesize = getpagesize();
	state_wr.thrash = thrash;
	state_wr.write = true;
	count = 100 * (state_wr.ms.len / (state_wr.ms.line * 100) + 1);

	/*
	 * Now walk them and time it.
	 */
	benchmp_f benchmark = NULL;
	const bool cc_mode = (shared_flag == false || open_flag == UBSM_FLAG_CACHE);
	switch (grain_size) {
		case GRAIN_SIZE_8B:
			benchmark = benchmark_stores_8B;
			break;
		case GRAIN_SIZE_16B:
			benchmark = benchmark_stores_16B;
			break;
		case GRAIN_SIZE_32B:
			benchmark = benchmark_stores_32B;
			break;
		case GRAIN_SIZE_64B:
			benchmark = cc_mode ? benchmark_stores_64B_st1 : benchmark_stores_64B;
			break;
		case GRAIN_SIZE_128B:
			benchmark = cc_mode ? benchmark_stores_128B_st1 : benchmark_stores_128B;
			break;
		case GRAIN_SIZE_256B:
			benchmark = cc_mode ? benchmark_stores_256B_st1 : benchmark_stores_256B;
			break;
		default:
			fprintf(stderr, "grain size %d not supported\n", grain_size);
			exit(1);
	}
	benchmp(ub_lat_mem_wr_initialize, benchmark, ub_mem_wr_cleanup,
		100000, parallel, warmup, repetitions, &state_wr);

	/* We want to get to nanoseconds / store. */
	save_minimum();
	write_result = (1000. * (double)gettime()) / (double)(count * get_n());
	if (write_result == 0) { // terminate when mem creation fails
		exit(1);
	}

	state_wr.write = false;
	benchmp(ub_lat_mem_wr_initialize, baseline_loads_8B, ub_mem_wr_cleanup,
		100000, parallel, warmup, repetitions, &state_wr);
	save_minimum();
	baseline_result = (1000. * (double)gettime()) / (double)(count * get_n());

	result = write_result - baseline_result;
	fprintf(stderr, "%.5f %.3f-%.3f=%.3f\n", range / (1024. * 1024.), write_result, baseline_result, result);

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
