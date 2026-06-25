/*
 * lat_mem_wr_ub_shm.c - shared memory write latency via server/client pingpong,
 *                     for UB remote memory
 *
 * Usage: lat_mem_wr_ub_shm [-c] [-N <repetitions>] [-s] [-m <memory_flag>]
 *                        [-T <target_node>] [-H <target_hostname>]
 *                        [-k <target_socket>] [-u <target_numa>] [-p <target_port>]
 *                        <size>
 *
 * A new test suite added on top of the lmbench framework. It evaluates the
 * write latency of UB shared memory using a server/client pingpong mechanism
 * with a 4B write_flag and a 4B response flag.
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

// Status codes
#define SUCCESS 1
#define ERROR 0
#define WRITE_FLAG -1 // never be 1 or 0

// Shared memory constants
char shm_name[24]; // "pingpong_test_buffer" + 3位ID + 终止符 = 20+3+1=24
volatile int *target_shm = NULL; // beginning of shared memory, also as response flag and write flag
volatile int *lastone = NULL;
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
    lastone = (int*)((char *)target_shm + nbytes - 32);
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
    // void (*WR64BFunc)(volatile void *);
    // if (open_flag == 0) { // CC
    //     WR64BFunc = WR64B_st;
    // } else { // NC
    //     WR64BFunc = WR64B;
    // }
    struct timespec start, end;
    uint64_t rtt_ns = 0;
    result_t* results = (result_t*)malloc(sizeof_result(repetitions));
    insertinit(results);
    register volatile int *p = NULL;

    // srand(getpid());
    // int data = WRITE_FLAG;
    // int last_data = data;

    printf("begin to pingpong.\n");
    for (int i = 1; i <= repetitions; ++i) {
        memset((void *)target_shm, 0, nbytes);
        p = target_shm;

        // do { data = rand(); } while(data == WRITE_FLAG || data == 0 || data == last_data);
        // last_data = data;

        // Start latency measurement
        clock_gettime(CLOCK_MONOTONIC, &start);
        
        while (p <= lastone) {
#define	DOIT(i)	p[i]=
            DOIT(0) DOIT(1) DOIT(2) DOIT(3)
            DOIT(4) DOIT(5) DOIT(6) DOIT(7) 1;
            p += 8;
        }
#undef	DOIT
        // write flag: release
        asm volatile ("stlr %w[val], [%[p]]" 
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
    // void (*RD64BFunc)(long long *, volatile void *);
    // if (open_flag == 0 || open_flag & 8) { // CC
    //     RD64BFunc = RD64B_ld;
    // } else { // NC
    //     RD64BFunc = RD64B;
    // }

    register volatile int *p = NULL;
    uint64 num_ints = nbytes / sizeof(int);
    uint64 target_sum = num_ints + WRITE_FLAG - 1;
    uint64 sum = 0;
    register int flag = 0;

    // Target process: waits for signal, responds
    for (int i = 1; i <= repetitions; ++i) {
        p = target_shm;
        sum = 0;
        flag = 0;

        // read flag: acquire
        do {
            asm volatile ("ldar %w[flag], [%[p]]" 
                        : [flag] "=r"(flag)
                        : [p] "r"(target_shm)
                        : "memory");
        } while (flag != WRITE_FLAG);

        while (p <= lastone) {
		    sum +=
#define	DOIT(i)	p[i]+
            DOIT(0) DOIT(1) DOIT(2) DOIT(3)
            DOIT(4) DOIT(5) DOIT(6) p[7];
            p += 8;
        }
#undef	DOIT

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
	char *usage = "client: -c [-N <repetitions>] [-m <0 or 2 or 4 or 6 or 8 or 12 or 40 or 44>]"
	              " [-T <target_node>] [-s <use shared mem>]"
	              " [-n <buffer_name>] <size>\n"
	              "OR server: [-N <repetitions>] [-m <0 or 2 or 4 or 6 or 8 or 12 or 40 or 44>]"
	              " [-T <target_node>] [-s <use shared mem>]"
	              " [-n <buffer_name>] <size>\n"
	              "Memory size must be a multiple of 32B.\n"
	              "Example (server):  lat_mem_wr_ub_shm -N 10 -s -m 8 -T 0 16k\n"
	              "Example (client):  lat_mem_wr_ub_shm -c -N 10 -s -m 8 -T 0 16k\n";

	while (( c = getopt(ac, av, "csvT:m:N:n:")) != EOF) {
		switch(c) {
        case 'N':
			repetitions = atoi(optarg);
			break;
        case 'T':
			target_node = atoi(optarg);
			if (target_node < 0 || target_node > MAX_HOST_NUM) lmbench_usage(ac, av, usage);
			break;
		case 'c': /* Client */
			server = false;
            break;
        case 's':
			shared_flag = true;
			break;
        case 'm':
            open_flag = atoi(optarg);
			if (open_flag != 0 && open_flag != 2 && open_flag != 4 && open_flag != 6 && open_flag != 8 && open_flag != 12 && open_flag != 40 && open_flag != 44) {
				lmbench_usage(ac, av, usage);
			}
			break;
        case 'n':
            buffer_suffix = atoi(optarg);
			if (buffer_suffix < 0 || buffer_suffix > 999) {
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
	if (nbytes < 32 || nbytes % 32) { /* this is the number of bytes in the loop */
		lmbench_usage(ac, av, usage);
	}

    snprintf(shm_name, sizeof(shm_name), "pingpong_test_buffer%03d", buffer_suffix);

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