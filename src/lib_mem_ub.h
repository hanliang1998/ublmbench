/*
 * lib_mem_ub.h - lmbench memory library extensions for UB remote memory
 *
 * Declares the UB shared/lease memory allocation interface that is plugged
 * into the lmbench benchmarking framework.
 *
 * Copyright (c) 1994 Larry McVoy.
 * Copyright (c) 2000 Carl Staelin.
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 *
 * Distributed under the FSF GPL with additional restriction that results
 * may published only if:
 * (1) the benchmark is unmodified, and
 * (2) the version in the sccsid below is included in the report.
 * Support for this development by Sun Microsystems is gratefully acknowledged.
 */

#ifndef LMBENCH_MEM_UB_H
#define LMBENCH_MEM_UB_H

#include <stdbool.h>
#include <stddef.h>
#include <ubs_mem_def.h>
#include <ubs_mem.h>
#include "lib_mem.h"

/* Memory sizes for bandwidth/latency tests */
#define BYTE_2MB (2UL * 1024 * 1024)
#define BYTE_4MB (4UL * 1024 * 1024)
#define BYTE_512MB (512UL * 1024 * 1024)
#define PAGE_SIZE_64KB (64UL * 1024)

typedef enum {
    MEM_SIZE_16B = 16U,
    MEM_SIZE_32B = 32U,
    MEM_SIZE_64B = 64U,
    MEM_SIZE_128B = 128U,
    MEM_SIZE_256B = 256U,
    MEM_SIZE_512B = 512U
} mem_size_t;

/* Grain sizes for memory operations */
typedef enum {
    GRAIN_SIZE_8B  = 8U,
    GRAIN_SIZE_16B = 16U,
    GRAIN_SIZE_32B = 32U,
    GRAIN_SIZE_64B = 64U,
    GRAIN_SIZE_128B = 128U,
    GRAIN_SIZE_256B = 256U
} grain_size_t;

static const uint64_t valid_flag_share[] = {
    /* CC: exporter and importers both cacheable, WR_DELAY_COMP not allowed */
    UBSM_FLAG_CACHE,                                                                       // 0
    UBSM_FLAG_MMAP_HUGETLB_PMD,                                                            // 32
    /* NC: exporter and importers both non-cacheable */
    UBSM_FLAG_NONCACHE,                                                                    // 2
    UBSM_FLAG_NONCACHE | UBSM_FLAG_WR_DELAY_COMP,                                          // 6
    UBSM_FLAG_NONCACHE | UBSM_FLAG_MMAP_HUGETLB_PMD,                                       // 34
    UBSM_FLAG_NONCACHE | UBSM_FLAG_WR_DELAY_COMP | UBSM_FLAG_MMAP_HUGETLB_PMD,             // 38
    /* Import NC: exporter cacheable, importers non-cacheable */
    UBSM_FLAG_ONLY_IMPORT_NONCACHE,                                                        // 8
    UBSM_FLAG_ONLY_IMPORT_NONCACHE | UBSM_FLAG_WR_DELAY_COMP,                              // 12
    UBSM_FLAG_ONLY_IMPORT_NONCACHE | UBSM_FLAG_MMAP_HUGETLB_PMD,                           // 40
    UBSM_FLAG_ONLY_IMPORT_NONCACHE | UBSM_FLAG_WR_DELAY_COMP | UBSM_FLAG_MMAP_HUGETLB_PMD, // 44
};

static const uint64_t valid_flag_lease[] = {
    UBSM_FLAG_CACHE,                                // 0
    UBSM_FLAG_MMAP_HUGETLB_PMD,                     // 32
    UBSM_FLAG_MALLOC_WITH_NUMA,                     // 64
};

#define MAX_SOCKET_NUM 2
#define MAX_PORT 8

#define SHM_SUFFIX_PID_LEN 6
#define SHM_SUFFIX_PID_RANGE 1000000
#define SHM_SUFFIX_USER_LEN 3
#define SHM_SUFFIX_USER_RANGE 1000

int hex_char_to_val(char c);
int hex_str_to_bytes(const char *hex_str, unsigned char *bytes);

#define TARGET_UNSET_UINT32 UINT32_MAX
#define TARGET_UNSET_SIZE  SIZE_MAX

struct mem_state_wr {
	struct mem_state ms;
	char *write_addr;
	char *write_base;
	ptrdiff_t write_offset;
	char write_shm_name_buf[14];
	size_t write_alloc_len;
	size_t write_own_len;
	bool thrash;
    bool write;
};

extern uint32_t target_slot;
extern uint32_t target_socket;
extern uint32_t target_numa;
extern uint32_t target_port;
extern size_t target_node;
extern char *target_hostname;
extern int open_flag;
extern bool shared_flag;
extern bool is_cc_shm;
void ub_stride_initialize(iter_t iterations, void* cookie);
void ub_thrash_initialize(iter_t iterations, void* cookie);
void ub_mem_cleanup(iter_t iterations, void* cookie);
void ub_malloc_stride_array(iter_t iterations, void* cookie);
int ub_init_mem(void);
void* ub_allocate_mem(const char *name, size_t num_bytes);
void* ub_map_shm(const char *name, size_t num_bytes);
int ub_free_mem(const char *name, size_t num_bytes, void* start);
int ub_unmap_shm(void* start, size_t num_bytes);
int ub_deallocate_shm(const char *name);
int ub_finalize_mem(void);
int ub_set_log(bool verbose);
int ub_set_ownership(const char *name, void *start, size_t num_bytes, int prot);
void ub_lat_mem_wr_initialize(iter_t iterations, void* cookie);
void ub_mem_wr_cleanup(iter_t iterations, void* cookie);

__attribute__((always_inline)) static inline size_t get_huge_page_size(void) {
	return (getpagesize() == (int)PAGE_SIZE_64KB) ? BYTE_512MB : BYTE_2MB;
}

__attribute__((always_inline)) static inline size_t get_malloc_bytes(size_t num_bytes) {
	size_t grain = BYTE_4MB;
	if (open_flag & UBSM_FLAG_MMAP_HUGETLB_PMD) {
		size_t huge = get_huge_page_size();
		if (huge > grain) {
			grain = huge;
		}
	}
	return ((num_bytes + grain - 1) & ~(size_t)(grain - 1));
}

__attribute__((always_inline)) static inline uint64_t RD16B(uint64_t sum, volatile void *remote) {
    asm volatile (
        "ld1 {v0.4s}, [%[remote]]\n\t"
        "addv s0, v0.4s\n\t"
        "fmov w2, s0\n\t"
        "add %[sum], %[sum], x2\n\t"
        : [sum] "+r" (sum)
        : [remote] "r" (remote), "m" (*(const char (*)[16]) remote)
        : "x2", "v0"
    );
    return sum;
}

__attribute__((always_inline)) static inline uint64_t RD32B(uint64_t sum, volatile void *remote) {
    asm volatile (
        "ld1 {v0.4s, v1.4s}, [%[remote]]\n\t"
        "add v0.4s, v0.4s, v1.4s\n\t"
        "addv s0, v0.4s\n\t"
        "fmov w2, s0\n\t"
        "add %[sum], %[sum], x2\n\t"
        : [sum] "+r" (sum)
        : [remote] "r" (remote), "m" (*(const char (*)[32]) remote)
        : "x2", "v0", "v1"
    );
    return sum;
}

__attribute__((always_inline)) static inline uint64_t RD64B(uint64_t sum, volatile void *remote) {
    asm volatile (
        "LD64B X4, [%[remote]]\n\t"
        "add x4, x4, x5\n\t"
        "add x6, x6, x7\n\t"
        "add x8, x8, x9\n\t"
        "add x10, x10, x11\n\t"
        "add x4, x4, x6\n\t"
        "add x8, x8, x10\n\t"
        "add x4, x4, x8\n\t"
        "add %[sum], %[sum], x4\n\t"
        : [sum] "+r" (sum)
        : [remote] "r" (remote), "m" (*(const char (*)[64]) remote)
        : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11"
    );
    return sum;
}

__attribute__((always_inline)) static inline uint64_t RD64B_ld1(uint64_t sum, volatile void *remote) {
    asm volatile (
        "ld1 {v0.2d, v1.2d, v2.2d, v3.2d}, [%[remote]]\n\t"
        "add v0.2d, v0.2d, v1.2d\n\t"
        "add v2.2d, v2.2d, v3.2d\n\t"
        "add v0.2d, v0.2d, v2.2d\n\t"
        "addp d0, v0.2d\n\t"
        "fmov x2, d0\n\t"
        "add %[sum], %[sum], x2\n\t"
        : [sum] "+r" (sum)
        : [remote] "r" (remote), "m" (*(const char (*)[64]) remote)
        : "x2", "v0", "v1", "v2", "v3"
    );
    return sum;
}

__attribute__((always_inline)) static inline void WR64B(volatile void *remote) {
    asm volatile (
        "mov x4, #0x0001\n\t"
        "mov x5, #0x0000\n\t"
        "mov x6, #0x0001\n\t"
        "mov x7, #0x0000\n\t"
        "mov x8, #0x0001\n\t"
        "mov x9, #0x0000\n\t"
        "mov x10, #0x0001\n\t"
        "mov x11, #0x0000\n\t"
        "ST64B X4, [%[remote]]\n\t"
        :
        : [remote] "r"(remote)
        : "memory", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11"
    );
}

__attribute__((always_inline)) static inline void WR64B_st1(volatile void *remote) {
    asm volatile (
        "mov w0, #1\n\t"
        "mov w1, #0\n\t"
        "ins v0.s[0], w0\n\t"
        "ins v0.s[1], w1\n\t"
        "ins v0.s[2], w1\n\t"
        "ins v0.s[3], w1\n\t"
        "mov v1.16b, v0.16b\n\t"
        "mov v2.16b, v0.16b\n\t"
        "mov v3.16b, v0.16b\n\t"
        "st1 {v0.4s, v1.4s, v2.4s, v3.4s}, [%[remote]]\n\t"
        :
        : [remote] "r"(remote)
        : "memory", "v0", "v1", "v2", "v3", "w0", "w1"
    );
}

#endif /* LMBENCH_MEM_UB_H */