/*
 * traverse_lat_rd_ub_64B.c - traverse-read latency benchmark with 64B granularity, for UB remote memory
 *
 * Usage: traverse_lat_rd_ub_64B [-P <parallelism>] [-W <warmup>] [-N <repetitions>]
 *                                 [-s] [-m <memory_flag>] [-T <target_node_or_slot>]
 *                                 [-H <target_hostname>] [-k <target_socket>] [-u <target_numa>]
 *                                 [-p <target_port>] <size> rd
 *
 * A new test suite added on top of the lmbench framework. It measures the
 * total time spent traversing a memory region at 64B (or smaller) read
 * granularity.
 *
 * Copyright (c) 1994-1996 Larry McVoy.
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 *
 * Distributed under the FSF GPL with additional restriction that results
 * may published only if:
 * (1) the benchmark is unmodified, and
 * (2) the version in the sccsid below is included in the report.
 * Support for this development by Sun Microsystems is gratefully acknowledged.
 */
char	*id = "$Id$";

#include "bench.h"
#include "lib_mem_ub.h"
#include <string.h>

#define TYPE    int

#define US_TO_NS 1000
#define MS_TO_US 1000
#define S_TO_US 1000000

/*
 * rd  - read every 64 byte
 *
 * All tests do 512 byte chunks in a loop.
 *
 * XXX - do a 64bit version of this.
 */
void	rd(iter_t iterations, void *cookie);
void	rd_ld1(iter_t iterations, void *cookie);
uint64	rd16(iter_t repetitions, void *cookie);
uint64	rd32(iter_t repetitions, void *cookie);
uint64	rd64(iter_t repetitions, void *cookie);
uint64	rd64_ld1(iter_t repetitions, void *cookie);
uint64	rd128(iter_t repetitions, void *cookie);
uint64	rd128_ld1(iter_t repetitions, void *cookie);
uint64	rd256(iter_t repetitions, void *cookie);
uint64	rd256_ld1(iter_t repetitions, void *cookie);
void	init_overhead(iter_t iterations, void *cookie);
void	init_loop(iter_t iterations, void *cookie);
void	cleanup(iter_t iterations, void *cookie);

typedef struct _state {
	double	overhead;
	size_t	nbytes;
	int	need_buf2;
	int	aligned;
	TYPE	*buf;
	TYPE	*buf2;
	TYPE	*buf2_orig;
	TYPE	*lastone;
	size_t	N;
	char	shm_name_buf[14]; // "lmbench" + 6位PID + 终止符 = 7+6+1=14
} state_t;

void	adjusted_bandwidth(uint64 t, uint64 b, uint64 iter, double ovrhd);

int
main(int ac, char **av)
{
	int	parallel = 1;
	int	warmup = 0;
	int	repetitions = -1;
	bool verbose = false;
	size_t	nbytes;
	state_t	state;
	int	c;
	char *usage = "[-P <parallelism>] [-W <warmup>] [-N <repetitions>]"
	              " [-m <in {0, 2, 6, 8, 12, 32, 34, 38, 40, 44, 64}>]"
	              " [-s] [-T <target_node or target_slot>]"
	              " [-H <target_hostname>]"
	              " [-k <target_socket>] [-u <target_numa>]"
	              " [-p <target_port>]"
	              " <size> what [conflict]\n"
	              "what: rd\n"
	              "<size> must be larger than 512B or in {16B 32B 64B 128B 256B}\n"
	              "Example (borrow):  traverse_lat_rd_ub_64B -P 1 -N 3 -W 3 -m 32 -T 2 -k 0 -u 0 -p 1 128M rd\n"
	              "Example (shared):  traverse_lat_rd_ub_64B -P 1 -N 3 -W 3 -s -m 8 -H node1 128M rd\n";

	state.overhead = 0;

	while (( c = getopt(ac, av, "svP:T:W:N:m:k:u:p:H:")) != EOF) {
		switch(c) {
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
		case 's':
			shared_flag = true;
			break;
        case 'm':
            open_flag = atoi(optarg);
			break;
		case 'v':
			verbose = true;
			break;
		default:
			lmbench_usage(ac, av, usage);
			break;
		}
	}

	/* should have two, possibly three [indicates align] arguments left */
	state.aligned = state.need_buf2 = 0;
	if (optind + 3 == ac) {
		state.aligned = 1;
	} else if (optind + 2 != ac) {
		lmbench_usage(ac, av, usage);
	}

	nbytes = state.nbytes = bytes(av[optind]);
	if (state.nbytes < MEM_SIZE_512B) { /* this is the number of bytes in the loop */
		if (state.nbytes != MEM_SIZE_16B && state.nbytes != MEM_SIZE_32B && state.nbytes != MEM_SIZE_64B && state.nbytes != MEM_SIZE_128B && state.nbytes != MEM_SIZE_256B) {
			lmbench_usage(ac, av, usage);
		}
		if (parallel > 1) {
			printf("parallel not supported with size smaller than 512B, continuing..\n");
			parallel = 1;
		}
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

	if (!streq(av[optind+1], "rd")) {
		lmbench_usage(ac, av, usage);
	}

	if (ub_set_log(verbose)) {
		exit(1);
	}

	uint64 timecost = 0;
	uint64 iter = 0;
	const bool cc_mode = (shared_flag == false || (open_flag & (UBSM_FLAG_NONCACHE | UBSM_FLAG_ONLY_IMPORT_NONCACHE)) == 0);
	if (state.nbytes >= MEM_SIZE_512B) {
		benchmp_f benchmark = cc_mode? rd_ld1 : rd;
		benchmp(init_loop, benchmark, cleanup, 0, parallel,
								warmup, repetitions, &state);
		timecost = gettime() * US_TO_NS;
		iter = get_n();
	} else {
		uint64 (*benchmark)(iter_t repetitions, void *cookie) = NULL;
		switch (state.nbytes) {
			case MEM_SIZE_16B: benchmark = rd16; break;
			case MEM_SIZE_32B: benchmark = rd32; break;
			case MEM_SIZE_64B: benchmark = cc_mode? rd64_ld1 : rd64; break;
			case MEM_SIZE_128B: benchmark = cc_mode? rd128_ld1 : rd128; break;
			case MEM_SIZE_256B: benchmark = cc_mode? rd256_ld1 : rd256; break;
			default: lmbench_usage(ac, av, usage);
		}
		init_loop(0, &state);
		timecost = benchmark(repetitions, &state);
		iter = repetitions;
		cleanup(0, &state);
	}

	adjusted_bandwidth(timecost, nbytes,
			   iter , state.overhead);

	return(0);
}

static inline void cc_set_ownership(state_t *state, int buf_prot)
{
	if (!is_cc_shm) return;
	ub_set_ownership(state->shm_name_buf, state->buf, state->nbytes, buf_prot);
}

void
init_overhead(iter_t iterations, void *cookie)
{
}

void init_loop(iter_t iterations, void *cookie)
{
	if (iterations) return;

	ub_init_mem();

	state_t *state = (state_t *) cookie;
	const long pid = getpid() % SHM_SUFFIX_PID_RANGE;
	snprintf(state->shm_name_buf, sizeof(state->shm_name_buf), "lmbench%0*ld", SHM_SUFFIX_PID_LEN, pid);
	state->buf = (TYPE *)ub_allocate_mem(state->shm_name_buf, state->nbytes);

	state->buf2_orig = NULL;
	state->lastone = (TYPE*)((char *)state->buf + state->nbytes - MEM_SIZE_512B);
	state->N = state->nbytes;

	if (!state->buf) {
		perror("malloc");
		exit(1);
	}

	cc_set_ownership(state, PROT_READ | PROT_WRITE);
	bzero((void*)state->buf, state->nbytes);
	cc_set_ownership(state, PROT_NONE);
}

void
cleanup(iter_t iterations, void *cookie)
{
	state_t *state = (state_t *) cookie;

	if (iterations) return;

	cc_set_ownership(state, PROT_NONE);

	ub_free_mem(state->shm_name_buf, state->nbytes, state->buf);
	ub_finalize_mem();
}

uint64
rd16(iter_t repetitions, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register volatile uint64 *p = (uint64*)state->buf;
    struct timespec start_time;
    struct timespec end_time;
	uint64 total_time_ns = 0;
	uint64 time_ns = 0;
	register long long sum = 0;
	while (repetitions-- > 0) {
    	clock_gettime(CLOCK_MONOTONIC, &start_time);
    	cc_set_ownership(state, PROT_READ);
#if 1
		sum = RD16B(sum, p);
#else
		sum += p[0] + p[1];
#endif
    	cc_set_ownership(state, PROT_NONE);
    	clock_gettime(CLOCK_MONOTONIC, &end_time);
		time_ns = tsdelta(&start_time, &end_time) - t_overhead_ns();
		printf("time_ns = %lld\n", time_ns);
    	total_time_ns += time_ns;
	}
	use_int(sum);
	return total_time_ns;
}

uint64
rd32(iter_t repetitions, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register volatile uint64 *p = (uint64*)state->buf;
    struct timespec start_time;
    struct timespec end_time;
	uint64 total_time_ns = 0;
	uint64 time_ns = 0;
	register long long sum = 0;
	while (repetitions-- > 0) {
    	clock_gettime(CLOCK_MONOTONIC, &start_time);
    	cc_set_ownership(state, PROT_READ);
#if 1
		sum = RD32B(sum, p);
#else
		sum += p[0] + p[1] + p[2] + p[3];
#endif
    	cc_set_ownership(state, PROT_NONE);
    	clock_gettime(CLOCK_MONOTONIC, &end_time);
		time_ns = tsdelta(&start_time, &end_time) - t_overhead_ns();
		printf("time_ns = %lld\n", time_ns);
    	total_time_ns += time_ns;
	}
	use_int(sum);
	return total_time_ns;
}

uint64
rd64(iter_t repetitions, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *p = state->buf;
    struct timespec start_time;
    struct timespec end_time;
	uint64 total_time_ns = 0;
	uint64 time_ns = 0;
	register long long sum = 0;
	while (repetitions-- > 0) {
    	clock_gettime(CLOCK_MONOTONIC, &start_time);
		sum = RD64B(sum, p);
    	clock_gettime(CLOCK_MONOTONIC, &end_time);
		time_ns = tsdelta(&start_time, &end_time) - t_overhead_ns();
		printf("time_ns = %lld\n", time_ns);
    	total_time_ns += time_ns;
	}
	use_int(sum);
	return total_time_ns;
}

uint64
rd64_ld1(iter_t repetitions, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *p = state->buf;
    struct timespec start_time;
    struct timespec end_time;
	uint64 total_time_ns = 0;
	uint64 time_ns = 0;
	register long long sum = 0;
	while (repetitions-- > 0) {
    	clock_gettime(CLOCK_MONOTONIC, &start_time);
    	cc_set_ownership(state, PROT_READ);
		sum = RD64B_ld1(sum, p);
    	cc_set_ownership(state, PROT_NONE);
    	clock_gettime(CLOCK_MONOTONIC, &end_time);
		time_ns = tsdelta(&start_time, &end_time) - t_overhead_ns();
		printf("time_ns = %lld\n", time_ns);
    	total_time_ns += time_ns;
	}
	use_int(sum);
	return total_time_ns;
}

uint64
rd128(iter_t repetitions, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *p = state->buf;
	register TYPE *p16 = p + 16;
    struct timespec start_time;
    struct timespec end_time;
	uint64 total_time_ns = 0;
	uint64 time_ns = 0;
	register long long sum = 0;
	while (repetitions-- > 0) {
    	clock_gettime(CLOCK_MONOTONIC, &start_time);
		sum = RD64B(sum, p);
		sum = RD64B(sum, p16);
    	clock_gettime(CLOCK_MONOTONIC, &end_time);
		time_ns = tsdelta(&start_time, &end_time) - t_overhead_ns();
		printf("time_ns = %lld\n", time_ns);
    	total_time_ns += time_ns;
	}
	use_int(sum);
	return total_time_ns;
}

uint64
rd128_ld1(iter_t repetitions, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *p = state->buf;
	register TYPE *p16 = p + 16;
    struct timespec start_time;
    struct timespec end_time;
	uint64 total_time_ns = 0;
	uint64 time_ns = 0;
	register long long sum = 0;
	while (repetitions-- > 0) {
    	clock_gettime(CLOCK_MONOTONIC, &start_time);
    	cc_set_ownership(state, PROT_READ);
		sum = RD64B_ld1(sum, p);
		sum = RD64B_ld1(sum, p16);
    	cc_set_ownership(state, PROT_NONE);
    	clock_gettime(CLOCK_MONOTONIC, &end_time);
		time_ns = tsdelta(&start_time, &end_time) - t_overhead_ns();
		printf("time_ns = %lld\n", time_ns);
    	total_time_ns += time_ns;
	}
	use_int(sum);
	return total_time_ns;
}

uint64
rd256(iter_t repetitions, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *p = state->buf;
	register TYPE *p16 = p + 16;
	register TYPE *p32 = p16 + 16;
	register TYPE *p48 = p32 + 16;
    struct timespec start_time;
    struct timespec end_time;
	uint64 total_time_ns = 0;
	uint64 time_ns = 0;
	register long long sum = 0;
	while (repetitions-- > 0) {
    	clock_gettime(CLOCK_MONOTONIC, &start_time);
		sum = RD64B(sum, p);
		sum = RD64B(sum, p16);
		sum = RD64B(sum, p32);
		sum = RD64B(sum, p48);
    	clock_gettime(CLOCK_MONOTONIC, &end_time);
		time_ns = tsdelta(&start_time, &end_time) - t_overhead_ns();
		printf("time_ns = %lld\n", time_ns);
    	total_time_ns += time_ns;
	}
	use_int(sum);
	return total_time_ns;
}

uint64
rd256_ld1(iter_t repetitions, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *p = state->buf;
	register TYPE *p16 = p + 16;
	register TYPE *p32 = p16 + 16;
	register TYPE *p48 = p32 + 16;
    struct timespec start_time;
    struct timespec end_time;
	uint64 total_time_ns = 0;
	uint64 time_ns = 0;
	register long long sum = 0;
	while (repetitions-- > 0) {
    	clock_gettime(CLOCK_MONOTONIC, &start_time);
    	cc_set_ownership(state, PROT_READ);
		sum = RD64B_ld1(sum, p);
		sum = RD64B_ld1(sum, p16);
		sum = RD64B_ld1(sum, p32);
		sum = RD64B_ld1(sum, p48);
    	cc_set_ownership(state, PROT_NONE);
    	clock_gettime(CLOCK_MONOTONIC, &end_time);
		time_ns = tsdelta(&start_time, &end_time) - t_overhead_ns();
		printf("time_ns = %lld\n", time_ns);
    	total_time_ns += time_ns;
	}
	use_int(sum);
	return total_time_ns;
}

void
rd(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *lastone = state->lastone;
	register long long sum = 0;

	while (iterations-- > 0) {
	    register TYPE *p = state->buf;
	    while (p <= lastone) {
#define	DOIT(i)	sum = RD64B(sum, p + (i));
		DOIT(0) DOIT(16) DOIT(32) DOIT(48)
		DOIT(64) DOIT(80) DOIT(96) DOIT(112)
		p += 128;
	    }
	}
	asm volatile ("dsb sy" : : : "memory");
	use_int(sum);
}
#undef DOIT

void
rd_ld1(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *lastone = state->lastone;
	register long long sum = 0;

	while (iterations-- > 0) {
	    cc_set_ownership(state, PROT_READ);
	    register TYPE *p = state->buf;
	    while (p <= lastone) {
#define	DOIT(i)	sum = RD64B_ld1(sum, p + (i));
		DOIT(0) DOIT(16) DOIT(32) DOIT(48)
		DOIT(64) DOIT(80) DOIT(96) DOIT(112)
		p += 128;
	    }
	    cc_set_ownership(state, PROT_NONE);
	}
	use_int(sum);
}
#undef DOIT


/*
 * Almost like bandwidth() in lib_timing.c, but we need to adjust
 * bandwidth based upon loop overhead.
 */
void adjusted_bandwidth(uint64 time, uint64 bytes, uint64 iter, double overhd)
{
#define MB	(1024. * 1024.)
#define MS_THRESHOLD_US 10
#define S_THRESHOLD_US 1000000
	extern FILE *ftiming;
	if (overhd) printf("warning: overhead %fus\n", overhd);
	double usecs = (double)time / (double)iter / US_TO_NS;
	double mb = bytes / MB;

	if (usecs <= 0.)
		return;

	if (!ftiming) ftiming = stderr;

	if (bytes < MEM_SIZE_512B) {
		(void) fprintf(ftiming, "%dB ", bytes);
	} else if (mb < 1.) {
		(void) fprintf(ftiming, "%.6fM ", mb);
	} else {
		(void) fprintf(ftiming, "%.2fM ", mb);
	}
	if (usecs < MS_THRESHOLD_US) {
		(void) fprintf(ftiming, "%.6fus\n", usecs);
	} else if (usecs < S_THRESHOLD_US) {
		(void) fprintf(ftiming, "%.3fms\n", usecs / MS_TO_US);
	} else {
		(void) fprintf(ftiming, "%.6fs\n", usecs / S_TO_US);
	}
}