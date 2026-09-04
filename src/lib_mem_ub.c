/*
 * lib_mem_ub.c - library of routines used to analyze the memory hierarchy
 *
 * %W% %@%
 *
 * Copyright (c) 2000 Carl Staelin.
 * Copyright (c) 1994 Larry McVoy.  
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * Distributed under the FSF GPL with
 * additional restriction that results may published only if
 * (1) the benchmark is unmodified, and
 * (2) the version in the sccsid below is included in the report.
 * Support for this development by Sun Microsystems is gratefully acknowledged.
 */

#include <stdbool.h>
#include <ubs_mem_def.h>
#include <ubs_mem.h>
#include "bench.h"
#include "lib_mem.h"
#include "lib_mem_ub.h"

extern void mem_reset(void);
extern size_t* words_initialize(size_t max, int scale);

ubsmem_regions_t regions;
uint32_t target_slot = TARGET_UNSET_UINT32;
uint32_t target_socket = TARGET_UNSET_UINT32;
uint32_t target_numa = TARGET_UNSET_UINT32;
uint32_t target_port = TARGET_UNSET_UINT32;
size_t target_node = TARGET_UNSET_SIZE;
char *target_hostname = NULL;
int open_flag = UBSM_FLAG_CACHE;
bool shared_flag = false;
bool is_cc_shm = false;

#define SUCCESS 0
#define ERROR 1

#define	MB	(1024*1024.0)
#define	BYTE_2MB (2 * 1024 * 1024)
#define	BYTE_4KB (4096)
#define	PAGE_ALIGN_UP(n, ps) (((n) + ((ps) - 1)) & ~(size_t)((ps) - 1))
#define HEX_A_VALUE 10

int ub_init_mem(void)
{
	ubsmem_options_t ubsm_shmem_opts;
	#ifdef DEBUG
		printf("calling ubsmem_init_attributes()\n");
	#endif
	int ret = ubsmem_init_attributes(&ubsm_shmem_opts); // empty func
	if (ret != UBSM_OK) {
		printf("Error ubsmem_init_attributes: %d\n", ret);
		exit(1);
	}

	#ifdef DEBUG
		printf("calling ubsmem_initialize()\n");
	#endif
	ret = ubsmem_initialize(&ubsm_shmem_opts);
	if (ret != UBSM_OK) {
		printf("Error ubsmem_initialize: %d\n", ret);
		exit(1);
	}

	return SUCCESS;
}

void* ub_allocate_mem(const char *name, size_t num_bytes)
{
	size_t malloc_bytes = get_malloc_bytes(num_bytes);
	int ret = SUCCESS;

	if (!shared_flag) {
		void *addr = NULL;
		if (target_slot == TARGET_UNSET_UINT32) {
			const char region_name[] = "default";
			ubsmem_distance_t mem_distance = DISTANCE_DIRECT_NODE;
			#ifdef DEBUG
				printf("calling ubsmem_lease_malloc()\n");
			#endif
			ret = ubsmem_lease_malloc(region_name,
			                          malloc_bytes,
			                          mem_distance,
			                          open_flag,
			                          &addr);
			if (ret != UBSM_OK) {
				printf("Error ubsmem_lease_malloc: %d\n", ret);
				return NULL;
			}
		} else {
			ubs_mem_location_t src_loc = {
				.slot_id = target_slot,
				.socket_id = target_socket,
				.numa_id = target_numa,
				.port_id = target_port
			};
			#ifdef DEBUG
				printf("calling ubsmem_lease_malloc_with_location()\n");
			#endif
			ret = ubsmem_lease_malloc_with_location(&src_loc,
			                                        malloc_bytes,
			                                        open_flag,
			                                        &addr);
			if (ret != UBSM_OK) {
				printf("Error ubsmem_lease_malloc_with_location: %d\n", ret);
				return NULL;
			}
		}
		printf("Success malloc lease memory\n");
		#ifdef DEBUG
			printf("VA = %p\n", addr);
		#endif
		return addr;
	}

	/* shared memory: allocate + map */
	if (!is_cc_shm) {
		is_cc_shm = ((open_flag & (UBSM_FLAG_NONCACHE | UBSM_FLAG_ONLY_IMPORT_NONCACHE)) == 0);
	}
	if (target_node != TARGET_UNSET_SIZE) {
		char region_name[12]; // "affinity_" + ID + '\0' = 9+2+1=11
		snprintf(region_name, sizeof(region_name), "affinity_%zu", target_node);
		#ifdef DEBUG
			printf("calling ubsmem_shmem_allocate(), name = %s\n", name);
		#endif
		ret = ubsmem_shmem_allocate(region_name,
		                            name,
		                            malloc_bytes,
		                            S_IRUSR | S_IWUSR, // 0600
		                            open_flag | UBSM_FLAG_MEM_ANONYMOUS);
		#ifdef DEBUG
			printf("called ubsmem_shmem_allocate(), name = %s, ret = %d\n", name, ret);
		#endif
		if (ret != UBSM_OK && ret != UBSM_ERR_UBSE) {
			if (ret == UBSM_ERR_ALREADY_EXIST) {
				printf("Shared mem %s already exists.\n", name);
			} else if (ret == UBSM_ERR_NOT_FOUND) {
				printf("Cannot find region %s\n", region_name);
			}
			printf("Error creating shared memory: %d\n", ret);
			return NULL;
		}
	} else {
		ubs_mem_provider_t provider;
		strncpy(provider.host_name, target_hostname, MAX_HOST_NAME_DESC_LENGTH - 1);
		provider.host_name[MAX_HOST_NAME_DESC_LENGTH - 1] = '\0';
		provider.socket_id = target_socket;
		provider.numa_id = target_numa;
		provider.port_id = target_port;
		#ifdef DEBUG
			printf("calling ubsmem_shmem_allocate_with_provider(), name = %s\n", name);
		#endif
		ret = ubsmem_shmem_allocate_with_provider(&provider,
		                                          name,
		                                          malloc_bytes,
		                                          S_IRUSR | S_IWUSR, // 0600
		                                          open_flag | UBSM_FLAG_MEM_ANONYMOUS);
		#ifdef DEBUG
			printf("called ubsmem_shmem_allocate_with_provider(), name = %s, ret = %d\n", name, ret);
		#endif
		if (ret != UBSM_OK && ret != UBSM_ERR_UBSE) {
			if (ret == UBSM_ERR_ALREADY_EXIST) {
				printf("Shared mem %s already exists.\n", name);
			}
			printf("Error creating shared memory: %d\n", ret);
			return NULL;
		}
	}

	void *local_ptr = ub_map_shm(name, num_bytes);
	if (!local_ptr) {
		ubsmem_shmem_deallocate(name);
		return NULL;
	}

	printf("Success malloc shared memory\n");
	return local_ptr;
}

void* ub_map_shm(const char *name, size_t num_bytes)
{
	size_t malloc_bytes = get_malloc_bytes(num_bytes);
	void *local_ptr = NULL;

	#ifdef DEBUG
		printf("calling ubsmem_shmem_map(), name = %s\n", name);
	#endif
	int ret = ubsmem_shmem_map(NULL,
	                           malloc_bytes,
	                           PROT_READ | PROT_WRITE,
	                           MAP_SHARED,
	                           name,
	                           0,
	                           &local_ptr);
	#ifdef DEBUG
		printf("called ubsmem_shmem_map(), name = %s, local_ptr = %p, ret = %d\n", name, local_ptr, ret);
	#endif
	if (ret != UBSM_OK) {
		printf("Error mapping shared memory: %d\n", ret);
		return NULL;
	}

	return local_ptr;
}

int ub_unmap_shm(void* start, size_t num_bytes)
{
	size_t malloc_bytes = get_malloc_bytes(num_bytes);
	#ifdef DEBUG
		printf("calling ubsmem_shmem_unmap(), local_ptr = %p\n", start);
	#endif
	if (ubsmem_shmem_unmap(start, malloc_bytes) != UBSM_OK) {
		#ifdef DEBUG
			printf("error ubsmem_shmem_unmap\n");
		#endif
		return ERROR;
	}
	#ifdef DEBUG
		printf("called ubsmem_shmem_unmap(), local_ptr = %p\n", start);
	#endif
	return SUCCESS;
}

int ub_deallocate_shm(const char *name)
{
	#ifdef DEBUG
		printf("calling ubsmem_shmem_deallocate(), name = %s\n", name);
	#endif
	if (ubsmem_shmem_deallocate(name) != UBSM_OK) {
		#ifdef DEBUG
			printf("error ubsmem_shmem_deallocate\n");
		#endif
		return ERROR;
	}
	#ifdef DEBUG
		printf("called ubsmem_shmem_deallocate(), name = %s\n", name);
	#endif
	return SUCCESS;
}

int ub_free_mem(const char *name, size_t num_bytes, void* start)
{
	int ret = SUCCESS;

	// lease memory
	if (shared_flag == false) {
		#ifdef DEBUG
			printf("calling ubsmem_lease_free(), local_ptr = %p, pid = %d\n", start, getpid());
		#endif
		if (ubsmem_lease_free(start) != UBSM_OK) {
			#ifdef DEBUG
				printf("error ubsmem_lease_free\n");
			#endif
			ret = ERROR;
		}

		return ret;
	}
	// shared memory

	if (ub_unmap_shm(start, num_bytes) != SUCCESS) {
		printf("Error unmapping shared memory: %p\n", start);
		ret = ERROR;
	}
	if (ub_deallocate_shm(name) != SUCCESS) {
		printf("Error deallocating shared memory: %s\n", name);
		ret = ERROR;
	}

	return ret;
}

int ub_finalize_mem(void)
{
	int ret = SUCCESS;

	#ifdef DEBUG
		printf("calling ubsmem_finalize()\n");
	#endif
	if (ubsmem_finalize() != UBSM_OK) {
		#ifdef DEBUG
			printf("error ubsmem_finalize\n");
		#endif
		ret = ERROR;
	}

	return ret;
}

int ub_set_ownership(const char *name, void *start, size_t num_bytes, int prot)
{
	static size_t page_size = 0;
	if (!page_size) {
		page_size = (open_flag & UBSM_FLAG_MMAP_HUGETLB_PMD) ? BYTE_2MB : BYTE_4KB;
	}
	size_t aligned_bytes = PAGE_ALIGN_UP(num_bytes, page_size);
	#ifdef DEBUG
		printf("calling ubsmem_shmem_set_ownership(), name = %s, start = %p, length = %zu, prot = %d\n",
		       name, start, aligned_bytes, prot);
	#endif
	int ret = ubsmem_shmem_set_ownership(name, start, aligned_bytes, prot);
	if (ret != UBSM_OK) {
		printf("Error ubsmem_shmem_set_ownership: %d\n", ret);
		return ERROR;
	}
	#ifdef DEBUG
		printf("called ubsmem_shmem_set_ownership(), name = %s, start = %p, ret = %d\n", name, start, ret);
	#endif
	return SUCCESS;
}

int ub_set_log(bool verbose)
{
	int log_level = 3;
	if (verbose) {
		log_level = 0;
	}
	return (ubsmem_set_logger_level(log_level) == UBSM_OK) ? SUCCESS : ERROR;
}

void ub_mem_cleanup(iter_t iterations, void* cookie)
{
	struct mem_state* state = (struct mem_state*)cookie;

	if (iterations) return;

	if (state->addr) {
		if (is_cc_shm) {
			ub_set_ownership(state->shm_name_buf, state->addr, state->maxlen + 2 * state->pagesize, PROT_NONE);
		}
		ub_free_mem(state->shm_name_buf, state->maxlen + 2 * state->pagesize, state->addr);
		ub_finalize_mem();
		state->addr = NULL;
	}
	if (state->lines) {
		free(state->lines);
		state->lines = NULL;
	}
	if (state->pages) {
		free(state->pages);
		state->pages = NULL;
	}
	if (state->words) {
		free(state->words);
		state->words = NULL;
	}
}

void ub_base_initialize(iter_t iterations, void* cookie)
{
	ub_init_mem();
	size_t	nwords, nlines, nbytes, npages, nmpages;
	size_t *pages;
	size_t *lines;
	size_t *words;
	struct mem_state* state = (struct mem_state*)cookie;
	register char *p = 0 /* lint */;

	if (iterations) return;

	state->initialized = 0;

	nbytes = state->len;
	nwords = state->line / sizeof(char*);
	nlines = state->pagesize / state->line;
	npages = (nbytes + state->pagesize - 1) / state->pagesize;
	nmpages= (state->maxlen + state->pagesize - 1) / state->pagesize;

	srand(getpid());

	words = NULL;
	lines = NULL;
	pages = permutation(nmpages, state->pagesize);

	const long pid = getpid() % SHM_SUFFIX_PID_RANGE;
	snprintf(state->shm_name_buf, sizeof(state->shm_name_buf), "lmbench%0*ld", SHM_SUFFIX_PID_LEN, pid);
	p = state->addr = (char*)ub_allocate_mem(state->shm_name_buf, state->maxlen + 2 * state->pagesize);
	if (!p) {
		perror("ub_base_initialize: malloc");
		exit(1);
	}
	if (is_cc_shm) {
		ub_set_ownership(state->shm_name_buf, p, state->maxlen + 2 * state->pagesize, PROT_NONE);
	}

	state->nwords = nwords;
	state->nlines = nlines;
	state->npages = npages;
	state->lines = lines;
	state->pages = pages;
	state->words = words;

	if (state->addr == NULL || pages == NULL)
		return;

	if ((unsigned long)p % state->pagesize) {
		p += state->pagesize - (unsigned long)p % state->pagesize;
	}
	state->base = p;
	state->initialized = 1;
	mem_reset();
}

/*
 * Create a circular list of pointers using a simple striding
 * algorithm.
 *
 * This access pattern corresponds to many array/matrix
 * algorithms.  It should be easily and correctly predicted
 * by any decent hardware prefetch algorithm.
 */
void
ub_stride_initialize(iter_t iterations, void* cookie)
{
	struct mem_state* state = (struct mem_state*)cookie;
	size_t	i;
	size_t	range = state->len;
	size_t	stride = state->line;
	char*	addr;

	ub_base_initialize(iterations, cookie);
	if (!state->initialized) return;
	addr = state->base;

	if (is_cc_shm) {
		ub_set_ownership(state->shm_name_buf, addr, state->maxlen + state->pagesize, PROT_READ | PROT_WRITE);
	}
	for (i = stride; i < range; i += stride) {
		*(char **)&addr[i - stride] = (char*)&addr[i];
	}
	*(char **)&addr[i - stride] = (char*)&addr[0];
	if (is_cc_shm) {
		ub_set_ownership(state->shm_name_buf, addr, state->maxlen + state->pagesize, PROT_READ);
	}
	state->p[0] = addr;
	mem_reset();
}

void ub_malloc_stride_array(iter_t iterations, void* cookie)
{
	struct mem_state* state = (struct mem_state*)cookie;
	size_t	i;
	size_t	range = state->len;
	size_t	stride = state->line;
	char*	addr;

	ub_base_initialize(iterations, cookie);
	if (!state->initialized) return;
	addr = state->base;
	state->p[0] = addr;
	mem_reset();
}

void
ub_thrash_initialize(iter_t iterations, void* cookie)
{
	struct mem_state* state = (struct mem_state*)cookie;
	size_t	i;
	size_t	j;
	size_t	cur;
	size_t	next;
	size_t	cpage;
	size_t	npage;
	char*	addr;

	ub_base_initialize(iterations, cookie);
	if (!state->initialized) return;
	addr = state->base;

	if (is_cc_shm) {
		ub_set_ownership(state->shm_name_buf, addr, state->maxlen + state->pagesize, PROT_READ | PROT_WRITE);
	}

	/*
	 * Create a circular list of pointers with a random access
	 * pattern.
	 *
	 * This stream corresponds more closely to linked list
	 * memory access patterns.  For large data structures each
	 * access will likely cause both a cache miss and a TLB miss.
	 *
	 * Access a different page each time.  This will eventually
	 * cause a tlb miss each page.  It will also cause maximal
	 * thrashing in the cache between the user data stream and
	 * the page table entries.
	 */
	if (state->len % state->pagesize) {
		state->nwords = state->len / state->line;
		state->words = words_initialize(state->nwords, state->line);
		if (!state->words) {
			perror("thrash_initialize: malloc");
			exit(1);
		}
		for (i = 0; i < state->nwords - 1; ++i) {
			*(char **)&addr[state->words[i]] = (char*)&addr[state->words[i+1]];
		}
		*(char **)&addr[state->words[i]] = addr;
		state->p[0] = addr;
	} else {
		state->nwords = state->pagesize / state->line;
		state->words = words_initialize(state->nwords, state->line);
		if (!state->words) {
			perror("thrash_initialize: malloc");
			exit(2);
		}
		for (i = 0; i < state->npages - 1; ++i) {
			cpage = state->pages[i];
			npage = state->pages[i + 1];
			for (j = 0; j < state->nwords; ++j) {
				cur = cpage + state->words[(i + j) % state->nwords];
				next = npage + state->words[(i + j + 1) % state->nwords];
				*(char **)&addr[cur] = (char*)&addr[next];
			}
		}
		cpage = state->pages[i];
		npage = state->pages[0];
		for (j = 0; j < state->nwords; ++j) {
			cur = cpage + state->words[(i + j) % state->nwords];
			next = npage + state->words[(j + 1) % state->nwords];
			*(char **)&addr[cur] = (char*)&addr[next];
		}
		state->p[0] = (char*)&addr[state->pages[0]];
	}
	if (is_cc_shm) {
		ub_set_ownership(state->shm_name_buf, addr, state->maxlen + state->pagesize, PROT_READ);
	}
	mem_reset();
}

int hex_char_to_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + HEX_A_VALUE;
    if (c >= 'A' && c <= 'F') return c - 'A' + HEX_A_VALUE;
    return -1;
}

int hex_str_to_bytes(const char *hex_str, unsigned char *bytes) {
    int byte_len = strlen(hex_str) / 2;
    for (int i = 0; i < byte_len; ++i) {
        char high = hex_str[2*i];
        char low = hex_str[2*i + 1];
        int high_val = hex_char_to_val(high);
        int low_val = hex_char_to_val(low);
        if (high_val == -1 || low_val == -1) {
            fprintf(stderr, "invalid char '%c' or '%c'\n", high, low);
            return -1;
        }
        bytes[i] = (high_val << 4) | low_val;
    }
    return 0;
}

void
ub_lat_mem_wr_initialize(iter_t iterations, void* cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;
	struct mem_state *state = &state_wr->ms;

	if (iterations) return;

	if (state_wr->thrash) {
		thrash_initialize(iterations, state);
	} else {
		stride_initialize(iterations, state);
	}
	if (!state->initialized) return;

	if (!state_wr->write) return;
	ub_init_mem();
	const long pid = getpid() % SHM_SUFFIX_PID_RANGE;
	snprintf(state_wr->write_shm_name_buf, sizeof(state_wr->write_shm_name_buf),
	         "lmbench%0*ld", SHM_SUFFIX_PID_LEN, pid);
	state_wr->write_addr = (char*)ub_allocate_mem(state_wr->write_shm_name_buf,
	                                                 state->maxlen + 2 * state->pagesize);
	if (!state_wr->write_addr) {
		perror("ub_lat_mem_wr_initialize: ub_allocate_mem");
		mem_cleanup(0, state);
		exit(1);
	}
	state_wr->write_base = state_wr->write_addr;
	if ((unsigned long)state_wr->write_base % state->pagesize) {
		state_wr->write_base += state->pagesize - (unsigned long)state_wr->write_base % state->pagesize;
	}

	state_wr->write_offset = state_wr->write_base - state->base;
	state_wr->write_alloc_len = state->maxlen + 2 * state->pagesize;
	state_wr->write_own_len = state->maxlen + state->pagesize;

	if (is_cc_shm) {
		ub_set_ownership(state_wr->write_shm_name_buf, state_wr->write_addr,
		                 state_wr->write_alloc_len, PROT_NONE);
	}

	mem_reset();
}

void
ub_mem_wr_cleanup(iter_t iterations, void* cookie)
{
	struct mem_state_wr *state_wr = (struct mem_state_wr*)cookie;

	if (iterations) return;

	mem_cleanup(iterations, &state_wr->ms);

	if (state_wr->write_addr) {
		if (is_cc_shm) {
			ub_set_ownership(state_wr->write_shm_name_buf, state_wr->write_addr,
			                 state_wr->write_alloc_len, PROT_NONE);
		}
		ub_free_mem(state_wr->write_shm_name_buf, state_wr->write_alloc_len, state_wr->write_addr);
		ub_finalize_mem();
		state_wr->write_addr = NULL;
		state_wr->write_base = NULL;
	}
}