/*
 * lat_mem_wr_ub_shm_64B.c - shared memory write latency via server/client pingpong,
 *                         64B granularity, for UB remote memory
 *
 * Usage: lat_mem_wr_ub_shm_64B [-c] [-N <repetitions>] [-s] [-m <memory_flag>]
 *                            [-T <target_node>] [-H <target_hostname>]
 *                            [-k <target_socket>] [-u <target_numa>] [-p <target_port>]
 *                            <size>
 *
 * A new test suite added on top of the lmbench framework. It evaluates the
 * write latency of UB shared memory at 64B granularity using a server/client
 * pingpong mechanism with ST64B (or fallback ld1/st1) instructions.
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

#include "bench.h"
#include "lib_mem_ub.h"

#define TYPE int64_t

// Status codes
#define SUCCESS 1
#define ERROR 0
#define WRITE_FLAG (-1LL) // never be 1 or 0

// Shared memory constants
char shm_name[24]; // "pingpong_test_buffer" + 3位ID + 终止符 = 20+3+1=24
volatile TYPE *target_shm = NULL; // beginning of shared memory, also as response flag and write flag
volatile TYPE *lastone = NULL;
size_t nbytes = 16 * 1024; //16k
int	repetitions = 10;

void init(bool is_server)
{
    ub_init_mem();
    if (is_server) {
        target_shm = ub_allocate_mem(shm_name, nbytes);
    } else {
        target_shm = ub_map_shm(shm_name, nbytes);
    }
    if (!target_shm) {
        exit(1);
    }
    lastone = (TYPE*)((char *)target_shm + nbytes - MEM_SIZE_512B);
    memset((void *)target_shm, 0, nbytes);
}

void cleanup(bool is_server)
{
    ub_unmap_shm((void *)target_shm, nbytes);
    if (!is_server) {
        ub_deallocate_shm(shm_name);
    }
    ub_finalize_mem();
}

void doclient(void)
{
    struct timespec start, end;
    uint64_t rtt_ns = 0;
    result_t* results = (result_t*)malloc(sizeof_result(repetitions));
    insertinit(results);
    register volatile TYPE *p = NULL;
    register const uint32_t unroll_size = (nbytes >= MEM_SIZE_512B) ? MEM_SIZE_512B : (uint32_t)nbytes;

    printf("begin to pingpong.\n");
    for (int i = 1; i <= repetitions; ++i) {
        memset((void *)target_shm, 0, nbytes);
        p = target_shm;

        // Start latency measurement
        clock_gettime(CLOCK_MONOTONIC, &start);

#define	DOIT(i)	WR64B(p + (i));
        if (unroll_size == MEM_SIZE_64B) {
            DOIT(0)
        } else if (unroll_size == MEM_SIZE_128B) {
            DOIT(0) DOIT(8)
        } else if (unroll_size == MEM_SIZE_256B) {
            DOIT(0) DOIT(8) DOIT(16) DOIT(24)
        } else {
            while (p <= lastone) {
            DOIT(0) DOIT(8) DOIT(16) DOIT(24)
            DOIT(32) DOIT(40) DOIT(48) DOIT(56)
            p += 64;
            }
        }
#undef DOIT

        // write flag: release
        asm volatile ("stlr %x[val], [%[p]]" 
              : 
              : [val] "r"(WRITE_FLAG), [p] "r"(target_shm)
              : "memory");

        while (*target_shm == WRITE_FLAG) {
            // Busy-wait for response
        }

        // Stop timing
        clock_gettime(CLOCK_MONOTONIC, &end);
        // Calculate total elapsed time in nanoseconds
        rtt_ns = tsdelta(&start, &end) - t_overhead_ns();
        insertsort(rtt_ns, 1, results);

        if (*target_shm == ERROR) {
            printf("server: memory verify error.\n");
            free(results);
            return;
        }
    }

    // Calculate and print average round-trip time
    set_results(results);
    printf("Median RTT: %llu ns\n", gettime()/get_n());
    save_average();
    printf("Average RTT: %llu ns\n", gettime()/get_n());
    save_minimum();
    printf("Minimum RTT: %llu ns\n", gettime()/get_n());
    free(results);
}

void doserver(void)
{
    register const bool cc_mode = (open_flag & UBSM_FLAG_ONLY_IMPORT_NONCACHE);
    register const uint32_t unroll_size = (nbytes >= MEM_SIZE_512B) ? MEM_SIZE_512B : (uint32_t)nbytes;

    register volatile TYPE *p = NULL;
    uint64 num_ints = nbytes / sizeof(int);
    register const uint64 target_sum = (num_ints >> 2) + WRITE_FLAG - 1;
    register uint64 sum = 0;
    register int64 flag = 0;

    // Target process: waits for signal, responds
    for (int i = 1; i <= repetitions; ++i) {
        p = target_shm;
        sum = 0;
        flag = 0;

        // read flag: acquire
        do {
            asm volatile ("ldar %x[flag], [%[p]]" 
                        : [flag] "=r"(flag)
                        : [p] "r"(target_shm)
                        : "memory");
        } while (flag != WRITE_FLAG);

        if (cc_mode) {
#define	DOIT(i)	sum = RD64B_ld1(sum, p + (i));
            if (unroll_size == MEM_SIZE_64B) {
                DOIT(0)
            } else if (unroll_size == MEM_SIZE_128B) {
                DOIT(0) DOIT(8)
            } else if (unroll_size == MEM_SIZE_256B) {
                DOIT(0) DOIT(8) DOIT(16) DOIT(24)
            } else {
                while (p <= lastone) {
                DOIT(0) DOIT(8) DOIT(16) DOIT(24)
                DOIT(32) DOIT(40) DOIT(48) DOIT(56)
                p += 64;
                }
            }
#undef DOIT
        } else {
#define	DOIT(i)	sum = RD64B(sum, p + (i));
            if (unroll_size == MEM_SIZE_64B) {
                DOIT(0)
            } else if (unroll_size == MEM_SIZE_128B) {
                DOIT(0) DOIT(8)
            } else if (unroll_size == MEM_SIZE_256B) {
                DOIT(0) DOIT(8) DOIT(16) DOIT(24)
            } else {
                while (p <= lastone) {
                DOIT(0) DOIT(8) DOIT(16) DOIT(24)
                DOIT(32) DOIT(40) DOIT(48) DOIT(56)
                p += 64;
                }
            }
#undef DOIT
        }

        if (sum == target_sum) {
            *target_shm = SUCCESS;
        } else {
            *target_shm = ERROR;
            printf("memory verify error\n");
            return;
        }
    }
}

int main(int ac, char **av)
{
	int c;
    bool server = true;
	bool verbose = false;
    int buffer_suffix = 0;
	char *usage = "client: -c [-N <repetitions>] [-m <2 or 6 or 8 or 12 or 34 or 38 or 40 or 44>]"
	              " -s [-T <target_node>] [-H <target_hostname>]"
	              " [-k <target_socket>] [-u <target_numa>]"
	              " [-p <target_port>] [-n <buf_name_suffix>] <size>\n"
	              "OR server: [-N <repetitions>] [-m <2 or 6 or 8 or 12 or 34 or 38 or 40 or 44>]"
	              " -s [-T <target_node>] [-H <target_hostname>]"
	              " [-k <target_socket>] [-u <target_numa>]"
	              " [-p <target_port>] [-n <buf_name_suffix>] <size>\n"
	              "<size> must be a multiple of 512B or one of {64B 128B 256B}.\n"
	              "Example (server):  lat_mem_wr_ub_shm_64B -N 10 -s -m 8 -H node1 16k\n"
	              "Example (client):  lat_mem_wr_ub_shm_64B -c -N 10 -s -m 8 -H node1 16k\n";

	while (( c = getopt(ac, av, "csvT:m:N:n:H:k:u:p:")) != EOF) {
		switch(c) {
        case 'N':
			repetitions = atoi(optarg);
            if (repetitions <= 0) {
                lmbench_usage(ac, av, usage);
            }
			break;
        case 'T':
			target_node = atoi(optarg);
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
		case 'c': /* Client */
			server = false;
            break;
        case 's':
			shared_flag = true;
			break;
        case 'm':
            open_flag = atoi(optarg);
			break;
        case 'n':
            buffer_suffix = atoi(optarg);
			if (buffer_suffix < 0 || buffer_suffix >= SHM_SUFFIX_USER_RANGE) {
				lmbench_usage(ac, av, usage);
			}
			break;
		case 'v':
			verbose = true;
			break;
		default:
			lmbench_usage(ac, av, usage);
			break;
		}
	}

    if (optind + 1 != ac) {
		lmbench_usage(ac, av, usage);
	}

    nbytes = bytes(av[optind]);
    if (!(nbytes >= MEM_SIZE_512B && nbytes % MEM_SIZE_512B == 0) && 
        nbytes != MEM_SIZE_64B && nbytes != MEM_SIZE_128B && nbytes != MEM_SIZE_256B) {
        fprintf(stderr, "Error: nbytes=%zu is not a supported size.\n", nbytes);
        fprintf(stderr, "Supported sizes: %zuB, %zuB, %zuB, or multiples of %zuB\n",
                MEM_SIZE_64B, MEM_SIZE_128B, MEM_SIZE_256B, MEM_SIZE_512B);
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
		if (!is_valid || (open_flag & (UBSM_FLAG_NONCACHE | UBSM_FLAG_ONLY_IMPORT_NONCACHE)) == 0) {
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
        lmbench_usage(ac, av, usage);
	}

    snprintf(shm_name, sizeof(shm_name), "pingpong_test_buffer%0*d", SHM_SUFFIX_USER_LEN, buffer_suffix);

	if (ub_set_log(verbose)) {
		exit(1);
	}

    init(server);
    if (server) {
        doserver();
    } else {
        doclient();
    }
    cleanup(server);

    return(0);
}