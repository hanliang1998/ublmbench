/*
 * bw_mem_ub.c - simple memory write bandwidth benchmark for UB remote memory
 *
 * Usage: bw_mem_ub [-P <parallelism>] [-W <warmup>] [-N <repetitions>]
 *                   [-s] [-m <memory_flag>] [-T <target_node_or_slot>]
 *                   [-H <target_hostname>] [-k <target_socket>] [-u <target_numa>]
 *                   [-p <target_port>] <size> what
 *                   what: rd wr rdwr rdwr21 cp fwr frd fcp bzero bcopy
 *
 * Based on the original lmbench bw_mem.c.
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

/*
 * rd - 4 byte read, 16 byte stride
 * wr - 4 byte write, 16 byte stride
 * rdwr - 4 byte read followed by 4 byte write to same place, 16 byte stride
 * rdwr21 - 8 byte read (2x 4B) then 4 byte write to adjacent place, 16 byte stride
 * cp - 4 byte read then 4 byte write to different place, 16 byte stride
 * fwr - write every 4 byte word
 * frd - read every 4 byte word
 * fcp - copy every 4 byte word
 *
 * All tests do 512 byte chunks in a loop.
 *
 * XXX - do a 64bit version of this.
 */
void	rd(iter_t iterations, void *cookie);
void	wr(iter_t iterations, void *cookie);
void	rdwr(iter_t iterations, void *cookie);
void	rdwr21(iter_t iterations, void *cookie);
void	mcp(iter_t iterations, void *cookie);
void	fwr(iter_t iterations, void *cookie);
void	frd(iter_t iterations, void *cookie);
void	fcp(iter_t iterations, void *cookie);
void	loop_bzero(iter_t iterations, void *cookie);
void	loop_bcopy(iter_t iterations, void *cookie);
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
	char	shm_name_buf2[16];
} state_t;

void	adjusted_bandwidth(uint64 t, uint64 b, uint64 iter, double ovrhd);
void	print_child_bandwidth(uint64 bytes, int parallel, double ovrhd);

bool debug = false;

int
main(int ac, char **av)
{
	int	parallel = 1;
	int	warmup = 0;
	int	repetitions = TRIES;
	bool verbose = false;
	size_t	nbytes;
	state_t	state;
	int	c;
	char *usage = "[-P <parallelism>] [-W <warmup>] [-N <repetitions>] [-v]"
	              " [-m <in {0, 2, 6, 8, 12, 32, 34, 38, 40, 44, 64}>]"
	              " [-s] [-T <target_node or target_slot>]"
	              " [-H <target_hostname>]"
	              " [-k <target_socket>] [-u <target_numa>]"
	              " [-p <target_port>]"
	              " <size> what [conflict]\n"
	              "what: rd wr rdwr rdwr21 cp fwr frd fcp bzero bcopy\n"
	              "<size> must be larger than 512\n"
	              "Example (borrow):  bw_mem_ub -P 1 -N 3 -W 3 -m 32 -T 2 -k 0 -u 0 -p 1 1G rd\n"
	              "Example (shared):  bw_mem_ub -P 1 -N 3 -W 3 -s -m 8 -H node1 1G rd\n";

	state.overhead = 0;

	while (( c = getopt(ac, av, "svDP:T:W:N:m:k:u:p:H:")) != EOF) {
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
		case 'D':
			debug = true;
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

	if (streq(av[optind+1], "cp") ||
	    streq(av[optind+1], "fcp") || streq(av[optind+1], "bcopy")) {
		state.need_buf2 = 1;
	}

	if (ub_set_log(verbose)) {
		exit(1);
	}

	if (streq(av[optind+1], "rd")) {
		benchmp(init_loop, rd, cleanup, 0, parallel,
			warmup, repetitions, &state);
	} else if (streq(av[optind+1], "wr")) {
		benchmp(init_loop, wr, cleanup, 0, parallel,
			warmup, repetitions, &state);
	} else if (streq(av[optind+1], "rdwr")) {
		benchmp(init_loop, rdwr, cleanup, 0, parallel,
			warmup, repetitions, &state);
	} else if (streq(av[optind+1], "rdwr21")) {
		benchmp(init_loop, rdwr21, cleanup, 0, parallel,
			warmup, repetitions, &state);
	} else if (streq(av[optind+1], "cp")) {
		benchmp(init_loop, mcp, cleanup, 0, parallel,
			warmup, repetitions, &state);
	} else if (streq(av[optind+1], "frd")) {
		benchmp(init_loop, frd, cleanup, 0, parallel,
			warmup, repetitions, &state);
	} else if (streq(av[optind+1], "fwr")) {
		benchmp(init_loop, fwr, cleanup, 0, parallel,
			warmup, repetitions, &state);
	} else if (streq(av[optind+1], "fcp")) {
		benchmp(init_loop, fcp, cleanup, 0, parallel,
			warmup, repetitions, &state);
	} else if (streq(av[optind+1], "bzero")) {
		benchmp(init_loop, loop_bzero, cleanup, 0, parallel,
			warmup, repetitions, &state);
	} else if (streq(av[optind+1], "bcopy")) {
		benchmp(init_loop, loop_bcopy, cleanup, 0, parallel,
			warmup, repetitions, &state);
	} else {
		lmbench_usage(ac, av, usage);
	}
	adjusted_bandwidth(gettime(), nbytes,
			   get_n() * parallel, state.overhead);
	if (verbose) {
		print_child_bandwidth(nbytes, parallel, state.overhead);
	}

	return(0);
}

static inline void cc_set_ownership(state_t *state, int buf_prot, int buf2_prot)
{
	if (!is_cc_shm) return;
	ub_set_ownership(state->shm_name_buf, state->buf, state->nbytes, buf_prot);
	if (state->buf2)
		ub_set_ownership(state->shm_name_buf2, state->buf2, state->nbytes, buf2_prot);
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
	if (debug) {
		printf("pid = %d, VA = %p\n", getpid(), state->buf);
	}

	state->buf2_orig = state->buf2 = NULL;
	state->lastone = (TYPE*)state->buf - 1;
	state->lastone = (TYPE*)((char *)state->buf + state->nbytes - MEM_SIZE_512B);
	state->N = state->nbytes;

	if (!state->buf) {
		perror("malloc");
		exit(1);
	}
	cc_set_ownership(state, PROT_READ | PROT_WRITE, 0);
	bzero((void*)state->buf, state->nbytes);
	cc_set_ownership(state, PROT_NONE, 0);

	if (state->need_buf2 == 1) {
		snprintf(state->shm_name_buf2, sizeof(state->shm_name_buf2), "lmbench2_%0*ld", SHM_SUFFIX_PID_LEN, pid);
		state->buf2_orig = state->buf2 = (TYPE *)ub_allocate_mem(state->shm_name_buf2, state->nbytes + 2048);
		if (!state->buf2) {
			perror("malloc");
			exit(1);
		}

		/* default is to have stuff unaligned wrt each other */
		/* XXX - this is not well tested or thought out */
		if (state->aligned) {
			char *tmp = (char *)state->buf2;

			tmp += 2048 - 128;
			state->buf2 = (TYPE *)tmp;
		}

		cc_set_ownership(state, PROT_NONE, PROT_NONE);
	}
}

void
cleanup(iter_t iterations, void *cookie)
{
	state_t *state = (state_t *) cookie;

	if (iterations) return;

	cc_set_ownership(state, PROT_NONE, PROT_NONE);

	ub_free_mem(state->shm_name_buf, state->nbytes, state->buf);

	if (state->buf2_orig) {
		ub_free_mem(state->shm_name_buf2, state->nbytes + 2048, state->buf2_orig);
	}

	ub_finalize_mem();
}

void
rd(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *lastone = state->lastone;
	register int sum = 0;

	while (iterations-- > 0) {
	    cc_set_ownership(state, PROT_READ, 0);
	    register TYPE *p = state->buf;
	    while (p <= lastone) {
		sum += 
#define	DOIT(i)	p[i]+
		DOIT(0) DOIT(4) DOIT(8) DOIT(12) DOIT(16) DOIT(20) DOIT(24)
		DOIT(28) DOIT(32) DOIT(36) DOIT(40) DOIT(44) DOIT(48) DOIT(52)
		DOIT(56) DOIT(60) DOIT(64) DOIT(68) DOIT(72) DOIT(76)
		DOIT(80) DOIT(84) DOIT(88) DOIT(92) DOIT(96) DOIT(100)
		DOIT(104) DOIT(108) DOIT(112) DOIT(116) DOIT(120) 
		p[124];
		p +=  128;
	    }
	    cc_set_ownership(state, PROT_NONE, 0);
	}
	use_int(sum);
}
#undef	DOIT

void
wr(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *lastone = state->lastone;

	while (iterations-- > 0) {
	    cc_set_ownership(state, PROT_READ | PROT_WRITE, 0);
	    register TYPE *p = state->buf;
	    while (p <= lastone) {
#define	DOIT(i)	p[i] = 1;
		DOIT(0) DOIT(4) DOIT(8) DOIT(12) DOIT(16) DOIT(20) DOIT(24)
		DOIT(28) DOIT(32) DOIT(36) DOIT(40) DOIT(44) DOIT(48) DOIT(52)
		DOIT(56) DOIT(60) DOIT(64) DOIT(68) DOIT(72) DOIT(76)
		DOIT(80) DOIT(84) DOIT(88) DOIT(92) DOIT(96) DOIT(100)
		DOIT(104) DOIT(108) DOIT(112) DOIT(116) DOIT(120) DOIT(124);
		p +=  128;
	    }
	    cc_set_ownership(state, PROT_READ, 0);
	}
}
#undef	DOIT

void
rdwr(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *lastone = state->lastone;
	register int sum = 0;

	while (iterations-- > 0) {
	    cc_set_ownership(state, PROT_READ | PROT_WRITE, 0);
	    register TYPE *p = state->buf;
	    while (p <= lastone) {
#define	DOIT(i)	sum += p[i]; p[i] = 1;
		DOIT(0) DOIT(4) DOIT(8) DOIT(12) DOIT(16) DOIT(20) DOIT(24)
		DOIT(28) DOIT(32) DOIT(36) DOIT(40) DOIT(44) DOIT(48) DOIT(52)
		DOIT(56) DOIT(60) DOIT(64) DOIT(68) DOIT(72) DOIT(76)
		DOIT(80) DOIT(84) DOIT(88) DOIT(92) DOIT(96) DOIT(100)
		DOIT(104) DOIT(108) DOIT(112) DOIT(116) DOIT(120) DOIT(124);
		p +=  128;
	    }
	    cc_set_ownership(state, PROT_READ, 0);
	}
	use_int(sum);
}
#undef	DOIT

void
rdwr21(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *lastone = state->lastone;
	register int sum = 0;

	while (iterations-- > 0) {
	    cc_set_ownership(state, PROT_READ | PROT_WRITE, 0);
	    register TYPE *p = state->buf;
	    while (p <= lastone) {
#define	DOIT(i)	sum += p[(i)] + p[(i)+1]; p[(i)+2] = 1;
		DOIT(0) DOIT(4) DOIT(8) DOIT(12) DOIT(16) DOIT(20) DOIT(24)
		DOIT(28) DOIT(32) DOIT(36) DOIT(40) DOIT(44) DOIT(48) DOIT(52)
		DOIT(56) DOIT(60) DOIT(64) DOIT(68) DOIT(72) DOIT(76)
		DOIT(80) DOIT(84) DOIT(88) DOIT(92) DOIT(96) DOIT(100)
		DOIT(104) DOIT(108) DOIT(112) DOIT(116) DOIT(120) DOIT(124);
		p +=  128;
	    }
	    cc_set_ownership(state, PROT_READ, 0);
	}
	use_int(sum);
}
#undef	DOIT

void
mcp(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *lastone = state->lastone;
	TYPE* p_save = NULL;

	while (iterations-- > 0) {
	    cc_set_ownership(state, PROT_READ, PROT_READ | PROT_WRITE);
	    register TYPE *p = state->buf;
	    register TYPE *dst = state->buf2;
	    while (p <= lastone) {
#define	DOIT(i)	dst[i] = p[i];
		DOIT(0) DOIT(4) DOIT(8) DOIT(12) DOIT(16) DOIT(20) DOIT(24)
		DOIT(28) DOIT(32) DOIT(36) DOIT(40) DOIT(44) DOIT(48) DOIT(52)
		DOIT(56) DOIT(60) DOIT(64) DOIT(68) DOIT(72) DOIT(76)
		DOIT(80) DOIT(84) DOIT(88) DOIT(92) DOIT(96) DOIT(100)
		DOIT(104) DOIT(108) DOIT(112) DOIT(116) DOIT(120) DOIT(124);
		p += 128;
		dst += 128;
	    }
	    p_save = p;
	    cc_set_ownership(state, PROT_NONE, PROT_READ);
	}
	use_pointer(p_save);
}
#undef	DOIT

void
fwr(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *lastone = state->lastone;
	TYPE* p_save = NULL;

	while (iterations-- > 0) {
	    cc_set_ownership(state, PROT_READ | PROT_WRITE, 0);
	    register TYPE *p = state->buf;
	    while (p <= lastone) {
#define	DOIT(i)	p[i]=
		DOIT(0) DOIT(1) DOIT(2) DOIT(3) DOIT(4) DOIT(5) DOIT(6)
		DOIT(7) DOIT(8) DOIT(9) DOIT(10) DOIT(11) DOIT(12)
		DOIT(13) DOIT(14) DOIT(15) DOIT(16) DOIT(17) DOIT(18)
		DOIT(19) DOIT(20) DOIT(21) DOIT(22) DOIT(23) DOIT(24)
		DOIT(25) DOIT(26) DOIT(27) DOIT(28) DOIT(29) DOIT(30)
		DOIT(31) DOIT(32) DOIT(33) DOIT(34) DOIT(35) DOIT(36)
		DOIT(37) DOIT(38) DOIT(39) DOIT(40) DOIT(41) DOIT(42)
		DOIT(43) DOIT(44) DOIT(45) DOIT(46) DOIT(47) DOIT(48)
		DOIT(49) DOIT(50) DOIT(51) DOIT(52) DOIT(53) DOIT(54)
		DOIT(55) DOIT(56) DOIT(57) DOIT(58) DOIT(59) DOIT(60)
		DOIT(61) DOIT(62) DOIT(63) DOIT(64) DOIT(65) DOIT(66)
		DOIT(67) DOIT(68) DOIT(69) DOIT(70) DOIT(71) DOIT(72)
		DOIT(73) DOIT(74) DOIT(75) DOIT(76) DOIT(77) DOIT(78)
		DOIT(79) DOIT(80) DOIT(81) DOIT(82) DOIT(83) DOIT(84)
		DOIT(85) DOIT(86) DOIT(87) DOIT(88) DOIT(89) DOIT(90)
		DOIT(91) DOIT(92) DOIT(93) DOIT(94) DOIT(95) DOIT(96)
		DOIT(97) DOIT(98) DOIT(99) DOIT(100) DOIT(101) DOIT(102)
		DOIT(103) DOIT(104) DOIT(105) DOIT(106) DOIT(107)
		DOIT(108) DOIT(109) DOIT(110) DOIT(111) DOIT(112)
		DOIT(113) DOIT(114) DOIT(115) DOIT(116) DOIT(117)
		DOIT(118) DOIT(119) DOIT(120) DOIT(121) DOIT(122)
		DOIT(123) DOIT(124) DOIT(125) DOIT(126) DOIT(127) 1;
		p += 128;
	    }
	    p_save = p;
	    cc_set_ownership(state, PROT_READ, 0);
	}
	use_pointer(p_save);
}
#undef	DOIT

void
frd(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register int sum = 0;
	register TYPE *lastone = state->lastone;

	while (iterations-- > 0) {
	    cc_set_ownership(state, PROT_READ, 0);
	    register TYPE *p = state->buf;
	    while (p <= lastone) {
		sum +=
#define	DOIT(i)	p[i]+
		DOIT(0) DOIT(1) DOIT(2) DOIT(3) DOIT(4) DOIT(5) DOIT(6)
		DOIT(7) DOIT(8) DOIT(9) DOIT(10) DOIT(11) DOIT(12)
		DOIT(13) DOIT(14) DOIT(15) DOIT(16) DOIT(17) DOIT(18)
		DOIT(19) DOIT(20) DOIT(21) DOIT(22) DOIT(23) DOIT(24)
		DOIT(25) DOIT(26) DOIT(27) DOIT(28) DOIT(29) DOIT(30)
		DOIT(31) DOIT(32) DOIT(33) DOIT(34) DOIT(35) DOIT(36)
		DOIT(37) DOIT(38) DOIT(39) DOIT(40) DOIT(41) DOIT(42)
		DOIT(43) DOIT(44) DOIT(45) DOIT(46) DOIT(47) DOIT(48)
		DOIT(49) DOIT(50) DOIT(51) DOIT(52) DOIT(53) DOIT(54)
		DOIT(55) DOIT(56) DOIT(57) DOIT(58) DOIT(59) DOIT(60)
		DOIT(61) DOIT(62) DOIT(63) DOIT(64) DOIT(65) DOIT(66)
		DOIT(67) DOIT(68) DOIT(69) DOIT(70) DOIT(71) DOIT(72)
		DOIT(73) DOIT(74) DOIT(75) DOIT(76) DOIT(77) DOIT(78)
		DOIT(79) DOIT(80) DOIT(81) DOIT(82) DOIT(83) DOIT(84)
		DOIT(85) DOIT(86) DOIT(87) DOIT(88) DOIT(89) DOIT(90)
		DOIT(91) DOIT(92) DOIT(93) DOIT(94) DOIT(95) DOIT(96)
		DOIT(97) DOIT(98) DOIT(99) DOIT(100) DOIT(101) DOIT(102)
		DOIT(103) DOIT(104) DOIT(105) DOIT(106) DOIT(107)
		DOIT(108) DOIT(109) DOIT(110) DOIT(111) DOIT(112)
		DOIT(113) DOIT(114) DOIT(115) DOIT(116) DOIT(117)
		DOIT(118) DOIT(119) DOIT(120) DOIT(121) DOIT(122)
		DOIT(123) DOIT(124) DOIT(125) DOIT(126) p[127];
		p += 128;
	    }
	    cc_set_ownership(state, PROT_NONE, 0);
	}
	use_int(sum);
}
#undef	DOIT

void
fcp(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *lastone = state->lastone;

	while (iterations-- > 0) {
	    cc_set_ownership(state, PROT_READ, PROT_READ | PROT_WRITE);
	    register TYPE *p = state->buf;
	    register TYPE *dst = state->buf2;
	    while (p <= lastone) {
#define	DOIT(i)	dst[i]=p[i];
		DOIT(0) DOIT(1) DOIT(2) DOIT(3) DOIT(4) DOIT(5) DOIT(6)
		DOIT(7) DOIT(8) DOIT(9) DOIT(10) DOIT(11) DOIT(12)
		DOIT(13) DOIT(14) DOIT(15) DOIT(16) DOIT(17) DOIT(18)
		DOIT(19) DOIT(20) DOIT(21) DOIT(22) DOIT(23) DOIT(24)
		DOIT(25) DOIT(26) DOIT(27) DOIT(28) DOIT(29) DOIT(30)
		DOIT(31) DOIT(32) DOIT(33) DOIT(34) DOIT(35) DOIT(36)
		DOIT(37) DOIT(38) DOIT(39) DOIT(40) DOIT(41) DOIT(42)
		DOIT(43) DOIT(44) DOIT(45) DOIT(46) DOIT(47) DOIT(48)
		DOIT(49) DOIT(50) DOIT(51) DOIT(52) DOIT(53) DOIT(54)
		DOIT(55) DOIT(56) DOIT(57) DOIT(58) DOIT(59) DOIT(60)
		DOIT(61) DOIT(62) DOIT(63) DOIT(64) DOIT(65) DOIT(66)
		DOIT(67) DOIT(68) DOIT(69) DOIT(70) DOIT(71) DOIT(72)
		DOIT(73) DOIT(74) DOIT(75) DOIT(76) DOIT(77) DOIT(78)
		DOIT(79) DOIT(80) DOIT(81) DOIT(82) DOIT(83) DOIT(84)
		DOIT(85) DOIT(86) DOIT(87) DOIT(88) DOIT(89) DOIT(90)
		DOIT(91) DOIT(92) DOIT(93) DOIT(94) DOIT(95) DOIT(96)
		DOIT(97) DOIT(98) DOIT(99) DOIT(100) DOIT(101) DOIT(102)
		DOIT(103) DOIT(104) DOIT(105) DOIT(106) DOIT(107)
		DOIT(108) DOIT(109) DOIT(110) DOIT(111) DOIT(112)
		DOIT(113) DOIT(114) DOIT(115) DOIT(116) DOIT(117)
		DOIT(118) DOIT(119) DOIT(120) DOIT(121) DOIT(122)
		DOIT(123) DOIT(124) DOIT(125) DOIT(126) DOIT(127)
		p += 128;
		dst += 128;
	    }
	    cc_set_ownership(state, PROT_NONE, PROT_READ);
	}
}

void
loop_bzero(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *p = state->buf;
	register size_t  N = state->N;

	while (iterations-- > 0) {
		cc_set_ownership(state, PROT_READ | PROT_WRITE, 0);
		bzero(p, N);
		cc_set_ownership(state, PROT_READ, 0);
	}
}

void
loop_bcopy(iter_t iterations, void *cookie)
{	
	state_t *state = (state_t *) cookie;
	register TYPE *p = state->buf;
	register TYPE *dst = state->buf2;
	register size_t  N = state->N;

	while (iterations-- > 0) {
		cc_set_ownership(state, PROT_READ, PROT_READ | PROT_WRITE);
		bcopy(p,dst,N);
		cc_set_ownership(state, PROT_NONE, PROT_READ);
	}
}

/*
 * Almost like bandwidth() in lib_timing.c, but we need to adjust
 * bandwidth based upon loop overhead.
 */
void adjusted_bandwidth(uint64 time, uint64 bytes, uint64 iter, double overhd)
{
#define MB	(1024. * 1024.)
	extern FILE *ftiming;
	double secs = ((double)time / (double)iter - overhd) / 1000000.0;
	double mb;
	
        mb = bytes / MB;

	if (secs <= 0.)
		return;

        if (!ftiming) ftiming = stderr;
	if (mb < 1.) {
		(void) fprintf(ftiming, "%.6f ", mb);
	} else {
		(void) fprintf(ftiming, "%.2f ", mb);
	}
	if (mb / secs < 1.) {
		(void) fprintf(ftiming, "%.6f\n", mb/secs);
	} else {
		(void) fprintf(ftiming, "%.2f\n", mb/secs);
	}
}

/*
 * Print each child's own bandwidth (from its own median time) and
 * the sum of them; requires -v.
 */
void print_child_bandwidth(uint64 bytes, int parallel, double overhd)
{
	extern FILE *ftiming;
	stats_t *child_stats = get_child_stats();
	double	mb = bytes / MB;
	double	bw_sum = 0.;
	int	i;

	if (!child_stats)
		return;

	if (!ftiming) ftiming = stderr;

	for (i = 0; i < parallel; ++i) {
		double	secs, bw;
		uint64	u = child_stats[i].time;
		uint64	n = child_stats[i].n;

		if (u == 0)
			continue;
		secs = ((double)u / (double)n - overhd) / 1000000.0;
		if (secs <= 0.)
			continue;
		bw = mb / secs;
		bw_sum += bw;
		(void) fprintf(ftiming, "child %d bandwidth: %.2f MB/sec\n",
				i, bw);
	}
	(void) fprintf(ftiming, "bandwidth sum: %.2f MB/sec\n", bw_sum);
}
