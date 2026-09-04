/*
 * ub_mem_demo.c - validity check for UB shared memory
 *
 * Usage: ub_mem_demo [-c] [-s] [-m <memory_flag>] [-T <target_node>]
 *                        [-H <target_hostname>] [-k <target_socket>] [-u <target_numa>]
 *                        [-p <target_port>] [-d <hex_pattern>] <size>
 *
 * A new test suite added on top of the lmbench framework. It writes a known
 * pattern into UB shared memory on the server and reads it back on the client
 * to confirm that the data round-trips correctly across nodes.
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

#define HEX_CHARS_PER_BYTE 2

// Shared memory constants
char shm_name[21]; // "mem_verify_buffer" + 3位ID + 终止符 = 17+3+1=21
volatile unsigned char *target_shm = NULL; // beginning of shared memory, also as response flag and write flag
size_t nbytes = MEM_SIZE_512B; // 512B
int data_len;
unsigned char *data_bytes = NULL;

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
	printf("begin to read:\n");
	register volatile unsigned char *p = target_shm;
	for (int i = 0; i < nbytes; ++i) {
		printf("%02x ", p[i]);
	}
	printf("\nreading finished\n");
}

void doserver(void)
{
    printf("begin to write, data:\n");
	for (int i = 0; i < data_len; ++i) printf(" %02x", data_bytes[i]);
	printf("\n");

	register volatile unsigned char *p = target_shm;
	for (int i = 0; i < nbytes; ++i) {
		p[i] = data_bytes[i % data_len];
	}

	// confirm writing
	asm volatile ("dsb sy" : : : "memory");

    printf("writing finished\n");
}

int main(int ac, char **av)
{
	int c;
    bool server = true;
	bool verbose = false;
    int buffer_suffix = 0;
	const char *hex_str = "55aa";
	char *usage = "client: -c [-m <0 or 2 or 6 or 8 or 12 or 32 or 34 or 38 or 40 or 44>]"
	              " -s [-T <target_node>] [-H <target_hostname>]"
	              " [-k <target_socket>] [-u <target_numa>]"
	              " [-p <target_port>] [-n <buf_name_suffix>] <size>\n"
	              "OR server: [-m <0 or 2 or 6 or 8 or 12 or 32 or 34 or 38 or 40 or 44>]"
	              " -s [-T <target_node>] [-H <target_hostname>]"
	              " [-k <target_socket>] [-u <target_numa>]"
	              " [-p <target_port>] [-n <buf_name_suffix>] [-d <data>]"
	              " <size>\n"
	              "Example (shared server):  ub_mem_demo -s -m 8 -H node1 -d 123ABC 1k\n"
	              "Example (shared client):  ub_mem_demo -c -s -m 8 -H node1 1k\n";

	while (( c = getopt(ac, av, "csvT:m:n:d:H:k:u:p:")) != EOF) {
		switch(c) {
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
		case 'd':
			hex_str = optarg;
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
	if (nbytes <= 0) { /* this is the number of bytes in the loop */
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
		lmbench_usage(ac, av, usage);
	}

	if (server) {
		int len = strlen(hex_str);
		if (len % HEX_CHARS_PER_BYTE != 0) { // 2 hex as 1 byte
			fprintf(stderr, "invalid data\n");
			exit(1);
		}
		data_len = len / HEX_CHARS_PER_BYTE;
		data_bytes = (unsigned char *)malloc(data_len);
		if (data_bytes == NULL) exit(1);

		if (hex_str_to_bytes(hex_str, data_bytes) != 0) {
            free(data_bytes);
			exit(1);
		}
	}

	snprintf(shm_name, sizeof(shm_name), "mem_verify_buffer%0*d", SHM_SUFFIX_USER_LEN, buffer_suffix);

	if (ub_set_log(verbose)) {
		exit(1);
	}

    init(server);
    if (server) {
        doserver();
        free(data_bytes);
    } else {
        doclient();
    }
    cleanup(server);

    return(0);
}