/*
 * ub_gpu_hold.c - map UB lease/share memory, keep it, probe with an NVIDIA GPU
 *
 * Usage: ub_gpu_hold [-s] [-m <memory_flag>] [-T <target_node_or_slot>]
 *                    [-H <target_hostname>] [-k <target_socket>] [-u <target_numa>]
 *                    [-p <target_port>] [-n <buf_name_suffix>] [-G <gpu>]
 *                    [-B <gpu_copy_bytes>] [-x] [-r] [-v] <size>
 *
 * Allocates borrowed or shared remote memory the same way as the other UB
 * lmbench tools, maps it NC or cacheable, and does not unmap it by default.
 * Then loads libcuda.so.1 and asks the GPU (typically an A100) to register
 * and DMA-copy from that host VA. NC mappings are expected in the high half
 * of the 48-bit ARM VA (bit 47 set, >= 2^47). A100 host addressing is 47-bit,
 * so that path should fail; cacheable mappings in the low half may succeed.
 *
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 *
 * Distributed under the FSF GPL with additional restriction that results
 * may published only if:
 * (1) the benchmark is unmodified, and
 * (2) the version in the sccsid below is included in the report.
 */

#include "bench.h"
#include "lib_mem_ub.h"

#include <dlfcn.h>
#include <stdint.h>
#include <string.h>
#include <sys/select.h>

#define CPU_PROBE_BYTES 64
#define DEFAULT_GPU_COPY 4096
#define A100_HOST_VA_BITS 47
#define BIT47 (1UL << 47)
#define BIT48 (1UL << 48)

#define CU_MEMHOSTREGISTER_PORTABLE 0x01u
#define CU_MEMHOSTREGISTER_DEVICEMAP 0x02u
#define CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR 75
#define CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR 76

typedef int CUresult;
typedef int CUdevice;
typedef unsigned long long CUdeviceptr;
typedef struct CUctx_st *CUcontext;

static volatile sig_atomic_t g_stop;
static int do_release;
static char shm_name[32];
static void *mapped;
static size_t nbytes;
static size_t malloc_bytes;
static int gpu_index;
static size_t gpu_copy_bytes = DEFAULT_GPU_COPY;
static int exit_after_probe;
static int verbose;

static void on_stop(int sig)
{
	(void)sig;
	g_stop = 1;
}

static int mapping_is_nc(int flags)
{
	return (flags & (UBSM_FLAG_NONCACHE | UBSM_FLAG_ONLY_IMPORT_NONCACHE)) != 0;
}

static const char *flag_mode_name(int flags)
{
	if (flags & UBSM_FLAG_NONCACHE) {
		return "NC (exporter+importer non-cacheable)";
	}
	if (flags & UBSM_FLAG_ONLY_IMPORT_NONCACHE) {
		return "import-NC (exporter cacheable, importer NC)";
	}
	return "CC (cacheable)";
}

static void print_va_analysis(const void *addr, size_t len)
{
	uintptr_t va = (uintptr_t)addr;
	uintptr_t last = va + (len ? len - 1 : 0);
	uintptr_t a100_max = (1UL << A100_HOST_VA_BITS) - 1;
	int bit47 = (va & BIT47) != 0;
	int bit48 = (va & BIT48) != 0;
	int outside = (va > a100_max) || (last > a100_max);
	int expect_nc_high = mapping_is_nc(open_flag);

	printf("=== UB mapping ===\n");
	printf("pid=%d mode=%s flags=%d (%s)\n", getpid(),
	       shared_flag ? "shared" : "lease", open_flag, flag_mode_name(open_flag));
	printf("name=%s requested=%zu mapped_bytes=%zu\n",
	       shm_name, nbytes, malloc_bytes);
	printf("VA=%p .. %p  page_size=%ld align_off=%lu\n",
	       addr, (void *)last, sysconf(_SC_PAGESIZE),
	       (unsigned long)(va % (unsigned long)sysconf(_SC_PAGESIZE)));
	printf("bit47=%d bit48=%d  (>=2^47=%s, >=2^48=%s)\n",
	       bit47, bit48,
	       (va >= BIT47) ? "yes" : "no",
	       (va >= BIT48) ? "yes" : "no");
	printf("A100 47-bit host window is [0, 0x%lx]; this mapping is %s that window\n",
	       a100_max, outside ? "OUTSIDE" : "INSIDE");
	if (expect_nc_high) {
		printf("NC/import-NC is expected in the high half of the 48-bit VA "
		       "(bit 47 set). GPU register/copy is expected to FAIL.\n");
	} else {
		printf("Cacheable mappings are typically below 2^47. GPU access may succeed.\n");
	}
}

static void print_matching_maps(const void *addr, size_t len)
{
	char line[512];
	FILE *fp;
	unsigned long start, end;
	unsigned long first = (unsigned long)addr;
	unsigned long last = first + (len ? len - 1 : 0);

	printf("=== /proc/self/maps ===\n");
	fp = fopen("/proc/self/maps", "r");
	if (!fp) {
		perror("fopen /proc/self/maps");
		return;
	}
	while (fgets(line, sizeof(line), fp) != NULL) {
		if (sscanf(line, "%lx-%lx", &start, &end) != 2) {
			continue;
		}
		if (end <= first || start > last) {
			continue;
		}
		fputs(line, stdout);
	}
	fclose(fp);
}

static int cpu_probe(void *addr)
{
	volatile unsigned char *p = addr;
	unsigned char expect[CPU_PROBE_BYTES];
	int i;
	int mismatch = 0;

	printf("=== CPU probe (%d bytes) ===\n", CPU_PROBE_BYTES);
	for (i = 0; i < CPU_PROBE_BYTES; i++) {
		expect[i] = (unsigned char)(0xA0 + (i & 0x0F));
		p[i] = expect[i];
	}
	asm volatile("" ::: "memory");
	for (i = 0; i < CPU_PROBE_BYTES; i++) {
		if (p[i] != expect[i]) {
			mismatch++;
		}
	}
	if (mismatch) {
		printf("CPU readback mismatches=%d (first bytes:", mismatch);
		for (i = 0; i < 16; i++) {
			printf(" %02x", p[i]);
		}
		printf(")\n");
		return -1;
	}
	printf("CPU write+readback OK, first 16B:");
	for (i = 0; i < 16; i++) {
		printf(" %02x", p[i]);
	}
	printf("\n");
	return 0;
}

struct cuda_api {
	void *handle;
	CUresult (*Init)(unsigned int);
	CUresult (*DeviceGetCount)(int *);
	CUresult (*DeviceGet)(CUdevice *, int);
	CUresult (*DeviceGetName)(char *, int, CUdevice);
	CUresult (*DeviceGetAttribute)(int *, int, CUdevice);
	CUresult (*DevicePrimaryCtxRetain)(CUcontext *, CUdevice);
	CUresult (*CtxSetCurrent)(CUcontext);
	CUresult (*CtxCreate)(CUcontext *, unsigned int, CUdevice);
	CUresult (*MemHostRegister)(void *, size_t, unsigned int);
	CUresult (*MemHostUnregister)(void *);
	CUresult (*MemHostGetDevicePointer)(CUdeviceptr *, void *, unsigned int);
	CUresult (*MemAlloc)(CUdeviceptr *, size_t);
	CUresult (*MemFree)(CUdeviceptr);
	CUresult (*MemcpyHtoD)(CUdeviceptr, const void *, size_t);
	CUresult (*MemcpyDtoH)(void *, CUdeviceptr, size_t);
	CUresult (*GetErrorName)(CUresult, const char **);
	CUresult (*GetErrorString)(CUresult, const char **);
};

static void *dlsym2(void *h, const char *a, const char *b)
{
	void *p = dlsym(h, a);
	if (p == NULL && b != NULL) {
		p = dlsym(h, b);
	}
	return p;
}

static void print_cu(const struct cuda_api *api, const char *op, CUresult r)
{
	const char *name = NULL;
	const char *str = NULL;

	if (api->GetErrorName) {
		(void)api->GetErrorName(r, &name);
	}
	if (api->GetErrorString) {
		(void)api->GetErrorString(r, &str);
	}
	printf("%s -> %s (%d)", op, name ? name : "?", (int)r);
	if (str && str[0]) {
		printf(" %s", str);
	}
	printf("\n");
}

static int load_cuda(struct cuda_api *api)
{
	memset(api, 0, sizeof(*api));
	api->handle = dlopen("libcuda.so.1", RTLD_NOW);
	if (api->handle == NULL) {
		api->handle = dlopen("libcuda.so", RTLD_NOW);
	}
	if (api->handle == NULL) {
		printf("dlopen libcuda.so.1 failed: %s\n", dlerror());
		printf("Install the NVIDIA driver on this node (A100). "
		       "This binary does not need the CUDA toolkit to compile.\n");
		return -1;
	}
	api->Init = dlsym2(api->handle, "cuInit", NULL);
	api->DeviceGetCount = dlsym2(api->handle, "cuDeviceGetCount", NULL);
	api->DeviceGet = dlsym2(api->handle, "cuDeviceGet", NULL);
	api->DeviceGetName = dlsym2(api->handle, "cuDeviceGetName", NULL);
	api->DeviceGetAttribute = dlsym2(api->handle, "cuDeviceGetAttribute", NULL);
	api->DevicePrimaryCtxRetain = dlsym2(api->handle, "cuDevicePrimaryCtxRetain", NULL);
	api->CtxSetCurrent = dlsym2(api->handle, "cuCtxSetCurrent", NULL);
	api->CtxCreate = dlsym2(api->handle, "cuCtxCreate_v2", "cuCtxCreate");
	api->MemHostRegister = dlsym2(api->handle, "cuMemHostRegister", "cuMemHostRegister_v2");
	api->MemHostUnregister = dlsym2(api->handle, "cuMemHostUnregister", NULL);
	api->MemHostGetDevicePointer = dlsym2(api->handle,
	                                      "cuMemHostGetDevicePointer_v2",
	                                      "cuMemHostGetDevicePointer");
	api->MemAlloc = dlsym2(api->handle, "cuMemAlloc_v2", "cuMemAlloc");
	api->MemFree = dlsym2(api->handle, "cuMemFree_v2", "cuMemFree");
	api->MemcpyHtoD = dlsym2(api->handle, "cuMemcpyHtoD_v2", "cuMemcpyHtoD");
	api->MemcpyDtoH = dlsym2(api->handle, "cuMemcpyDtoH_v2", "cuMemcpyDtoH");
	api->GetErrorName = dlsym2(api->handle, "cuGetErrorName", NULL);
	api->GetErrorString = dlsym2(api->handle, "cuGetErrorString", NULL);
	if (!api->Init || !api->DeviceGetCount || !api->DeviceGet ||
	    !api->DeviceGetName || !api->MemHostRegister || !api->MemAlloc ||
	    !api->MemcpyHtoD || !api->MemcpyDtoH) {
		printf("libcuda is missing required driver symbols\n");
		return -1;
	}
	return 0;
}

static int gpu_probe(void *addr, size_t map_len, size_t copy_len, int keep_cuda)
{
	struct cuda_api api;
	CUresult r;
	int count = 0;
	CUdevice dev = 0;
	CUcontext ctx = NULL;
	char name[256];
	int major = 0;
	int minor = 0;
	unsigned int reg_flags = CU_MEMHOSTREGISTER_PORTABLE | CU_MEMHOSTREGISTER_DEVICEMAP;
	int registered = 0;
	CUdeviceptr mapped_dptr = 0;
	CUdeviceptr dbuf = 0;
	void *host_out = NULL;
	int rc = -1;

	printf("=== GPU probe (libcuda) ===\n");
	if (copy_len > map_len) {
		copy_len = map_len;
	}
	if (copy_len == 0) {
		printf("GPU copy length is 0, skip\n");
		return -1;
	}

	if (load_cuda(&api) != 0) {
		return -1;
	}

	r = api.Init(0);
	print_cu(&api, "cuInit", r);
	if (r != 0) {
		goto out;
	}

	r = api.DeviceGetCount(&count);
	print_cu(&api, "cuDeviceGetCount", r);
	printf("cuda device count=%d, using index=%d\n", count, gpu_index);
	if (r != 0 || count <= 0) {
		printf("No NVIDIA GPU visible. This test needs an A100 (or any NVIDIA GPU) on the importer.\n");
		goto out;
	}
	if (gpu_index < 0 || gpu_index >= count) {
		printf("GPU index %d is out of range [0, %d)\n", gpu_index, count);
		goto out;
	}

	r = api.DeviceGet(&dev, gpu_index);
	print_cu(&api, "cuDeviceGet", r);
	if (r != 0) {
		goto out;
	}
	memset(name, 0, sizeof(name));
	r = api.DeviceGetName(name, (int)sizeof(name) - 1, dev);
	print_cu(&api, "cuDeviceGetName", r);
	if (api.DeviceGetAttribute) {
		(void)api.DeviceGetAttribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, dev);
		(void)api.DeviceGetAttribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, dev);
	}
	printf("GPU[%d]=%s  compute=%d.%d  (A100 is 8.0)\n", gpu_index, name, major, minor);

	if (api.DevicePrimaryCtxRetain && api.CtxSetCurrent) {
		r = api.DevicePrimaryCtxRetain(&ctx, dev);
		print_cu(&api, "cuDevicePrimaryCtxRetain", r);
		if (r == 0) {
			r = api.CtxSetCurrent(ctx);
			print_cu(&api, "cuCtxSetCurrent", r);
		}
	} else if (api.CtxCreate) {
		r = api.CtxCreate(&ctx, 0, dev);
		print_cu(&api, "cuCtxCreate", r);
	} else {
		printf("no CUDA context constructor in libcuda\n");
		goto out;
	}
	if (r != 0) {
		goto out;
	}

	printf("cuMemHostRegister(%p, %zu, PORTABLE|DEVICEMAP)\n", addr, map_len);
	r = api.MemHostRegister(addr, map_len, reg_flags);
	print_cu(&api, "cuMemHostRegister", r);
	if (r != 0) {
		printf("GPU did not accept the host VA. For NC high addresses this is the expected A100 47-bit miss.\n");
		goto out;
	}
	registered = 1;

	if (api.MemHostGetDevicePointer) {
		r = api.MemHostGetDevicePointer(&mapped_dptr, addr, 0);
		print_cu(&api, "cuMemHostGetDevicePointer", r);
		if (r == 0) {
			printf("device pointer for mapping=0x%llx\n", (unsigned long long)mapped_dptr);
		}
	}

	r = api.MemAlloc(&dbuf, copy_len);
	print_cu(&api, "cuMemAlloc", r);
	if (r != 0) {
		goto out;
	}

	printf("cuMemcpyHtoD(gpu, host=%p, %zu)\n", addr, copy_len);
	r = api.MemcpyHtoD(dbuf, addr, copy_len);
	print_cu(&api, "cuMemcpyHtoD", r);
	if (r != 0) {
		printf("HtoD failed; GPU could not DMA from this host VA.\n");
		goto out;
	}

	host_out = malloc(copy_len);
	if (host_out == NULL) {
		printf("malloc(%zu) for DtoH buffer failed\n", copy_len);
		goto out;
	}
	memset(host_out, 0, copy_len);
	r = api.MemcpyDtoH(host_out, dbuf, copy_len);
	print_cu(&api, "cuMemcpyDtoH", r);
	if (r != 0) {
		goto out;
	}
	if (memcmp(host_out, addr, copy_len < CPU_PROBE_BYTES ? copy_len : CPU_PROBE_BYTES) != 0) {
		printf("GPU round-trip data does not match the CPU pattern\n");
		goto out;
	}
	printf("GPU HtoD+DtoH of %zu bytes matched the CPU pattern\n", copy_len);
	rc = 0;

out:
	if (host_out) {
		free(host_out);
	}
	if (dbuf && api.MemFree) {
		(void)api.MemFree(dbuf);
	}
	if (registered && keep_cuda) {
		printf("Leaving cuMemHostRegister in place (UB mapping is also still held).\n");
		return rc;
	}
	if (registered && api.MemHostUnregister) {
		CUresult ur = api.MemHostUnregister(addr);
		print_cu(&api, "cuMemHostUnregister", ur);
	}
	if (api.handle) {
		dlclose(api.handle);
	}
	return rc;
}

static void hold_until_stop(void)
{
	printf("=== hold ===\n");
	printf("Not calling unmap/deallocate/lease_free. Mapping stays until this process exits.\n");
	printf("pid=%d. Press Enter or send SIGINT/SIGTERM to exit (still no explicit release).\n",
	       getpid());
	signal(SIGINT, on_stop);
	signal(SIGTERM, on_stop);
	if (!isatty(STDIN_FILENO)) {
		printf("stdin is not a tty; waiting for signal only\n");
		while (!g_stop) {
			pause();
		}
		return;
	}
	while (!g_stop) {
		fd_set rfds;
		struct timeval tv;
		int n;

		FD_ZERO(&rfds);
		FD_SET(STDIN_FILENO, &rfds);
		tv.tv_sec = 1;
		tv.tv_usec = 0;
		n = select(STDIN_FILENO + 1, &rfds, NULL, NULL, &tv);
		if (n > 0) {
			break;
		}
	}
}

static void cleanup_mapping(void)
{
	if (mapped == NULL) {
		return;
	}
	if (shared_flag && !mapping_is_nc(open_flag)) {
		(void)ub_set_ownership(shm_name, mapped, malloc_bytes, PROT_NONE);
	}
	if (shared_flag) {
		if (ub_unmap_shm(mapped, nbytes) != 0) {
			printf("ub_unmap_shm failed for %p\n", mapped);
		}
		if (ub_deallocate_shm(shm_name) != 0) {
			printf("ub_deallocate_shm failed for %s\n", shm_name);
		}
	} else if (ub_free_mem(shm_name, nbytes, mapped) != 0) {
		printf("ub_lease_free failed for %p\n", mapped);
	}
	mapped = NULL;
	(void)ub_finalize_mem();
}

static void validate_location(int ac, char **av, char *usage)
{
	if (shared_flag) {
		size_t i;
		int is_valid = 0;

		for (i = 0; i < sizeof(valid_flag_share) / sizeof(valid_flag_share[0]); i++) {
			if ((uint64_t)open_flag == valid_flag_share[i]) {
				is_valid = 1;
				break;
			}
		}
		if (!is_valid) {
			lmbench_usage(ac, av, usage);
		}
		if (target_node != TARGET_UNSET_SIZE) {
			if (target_hostname != NULL || target_socket != TARGET_UNSET_UINT32 ||
			    target_numa != TARGET_UNSET_UINT32 || target_port != TARGET_UNSET_UINT32) {
				printf("Error: -T cannot be used with -H/-k/-u/-p\n");
				lmbench_usage(ac, av, usage);
			}
		} else if (target_hostname == NULL) {
			if (target_socket != TARGET_UNSET_UINT32 || target_numa != TARGET_UNSET_UINT32 ||
			    target_port != TARGET_UNSET_UINT32) {
				printf("Error: -k/-u/-p must be used with -H\n");
			} else {
				printf("Error: shared memory requires -T or -H\n");
			}
			lmbench_usage(ac, av, usage);
		} else if (target_port != TARGET_UNSET_UINT32 &&
		           target_socket == TARGET_UNSET_UINT32 &&
		           target_numa == TARGET_UNSET_UINT32) {
			printf("Error: -p must be used with -k or -u\n");
			lmbench_usage(ac, av, usage);
		}
		return;
	}

	{
		size_t i;
		int is_valid = 0;
		int has_any;
		int has_all;

		for (i = 0; i < sizeof(valid_flag_lease) / sizeof(valid_flag_lease[0]); i++) {
			if ((uint64_t)open_flag == valid_flag_lease[i]) {
				is_valid = 1;
				break;
			}
		}
		if (!is_valid) {
			printf("Error: lease flags are 0/32/64 (cacheable). Use -s -m 2 or -s -m 8 for NC.\n");
			lmbench_usage(ac, av, usage);
		}
		if (target_hostname != NULL) {
			printf("Error: -H is only for shared memory\n");
			lmbench_usage(ac, av, usage);
		}
		has_any = (target_slot != TARGET_UNSET_UINT32 || target_socket != TARGET_UNSET_UINT32 ||
		           target_numa != TARGET_UNSET_UINT32 || target_port != TARGET_UNSET_UINT32);
		has_all = (target_slot != TARGET_UNSET_UINT32 && target_socket != TARGET_UNSET_UINT32 &&
		           target_numa != TARGET_UNSET_UINT32 && target_port != TARGET_UNSET_UINT32);
		if (has_any && !has_all) {
			printf("Error: when specifying location, must provide all: -T -k -u -p\n");
			lmbench_usage(ac, av, usage);
		}
	}
}

int main(int ac, char **av)
{
	int c;
	int buffer_suffix = 0;
	char *usage =
		"[-s] [-m <0|2|6|8|12|32|34|38|40|44|64>] "
		"[-T <target_node or target_slot>] [-H <target_hostname>] "
		"[-k <target_socket>] [-u <target_numa>] [-p <target_port>] "
		"[-n <buf_name_suffix>] [-G <gpu_index>] [-B <gpu_copy_bytes>] "
		"[-x] [-r] [-v] <size>\n"
		"  -s  shared memory (omit for lease/borrow)\n"
		"  -m  UBSM flag: share NC=2, import-NC=8, CC=0; lease CC=0/32/64\n"
		"  -G  CUDA device index (default 0)\n"
		"  -B  GPU copy size in bytes (default 4096)\n"
		"  -x  exit after the GPU probe; still does not unmap unless -r\n"
		"  -r  unmap/deallocate before exit (default: hold, do not release)\n"
		"Example (share import-NC, expect A100 fail):  ub_gpu_hold -s -m 8 -H node1 4M\n"
		"Example (share CC):                           ub_gpu_hold -s -m 0 -H node1 4M\n"
		"Example (lease CC, UBSE picks lender):        ub_gpu_hold -m 0 4M\n";

	while ((c = getopt(ac, av, "sxrvT:m:n:H:k:u:p:G:B:")) != EOF) {
		switch (c) {
		case 'T':
			target_node = atoi(optarg);
			target_slot = atoi(optarg);
			if (target_node >= MAX_HOST_NUM) {
				lmbench_usage(ac, av, usage);
			}
			break;
		case 'H':
			target_hostname = optarg;
			break;
		case 'k':
			target_socket = atoi(optarg);
			if (target_socket >= MAX_SOCKET_NUM) {
				lmbench_usage(ac, av, usage);
			}
			break;
		case 'u':
			target_numa = atoi(optarg);
			break;
		case 'p':
			target_port = atoi(optarg);
			if (target_port >= MAX_PORT) {
				lmbench_usage(ac, av, usage);
			}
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
		case 'G':
			gpu_index = atoi(optarg);
			break;
		case 'B': {
			char *end = NULL;

			gpu_copy_bytes = (size_t)bytes(optarg);
			if (gpu_copy_bytes == 0) {
				gpu_copy_bytes = (size_t)strtoull(optarg, &end, 0);
				if (end == optarg || *end != '\0' || gpu_copy_bytes == 0) {
					lmbench_usage(ac, av, usage);
				}
			}
			break;
		}
		case 'x':
			exit_after_probe = 1;
			break;
		case 'r':
			do_release = 1;
			break;
		case 'v':
			verbose = 1;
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
	if (nbytes < MEM_SIZE_512B) {
		lmbench_usage(ac, av, usage);
	}

	validate_location(ac, av, usage);
	if (ub_set_log(verbose != 0)) {
		exit(1);
	}

	snprintf(shm_name, sizeof(shm_name), "ubgpuhold%0*d", SHM_SUFFIX_USER_LEN, buffer_suffix);
	malloc_bytes = get_malloc_bytes(nbytes);

	if (ub_init_mem() != 0) {
		exit(1);
	}
	mapped = ub_allocate_mem(shm_name, nbytes);
	if (mapped == NULL) {
		(void)ub_finalize_mem();
		exit(1);
	}

	if (shared_flag && !mapping_is_nc(open_flag)) {
		if (ub_set_ownership(shm_name, mapped, malloc_bytes, PROT_READ | PROT_WRITE) != 0) {
			printf("CC shared mapping needs ownership; GPU probe skipped\n");
			if (do_release) {
				cleanup_mapping();
			} else {
				printf("Leaving the mapping in place (no unmap).\n");
			}
			return 1;
		}
		printf("CC shared: acquired PROT_READ|PROT_WRITE ownership and will keep it\n");
	}

	print_va_analysis(mapped, malloc_bytes);
	print_matching_maps(mapped, malloc_bytes);
	if (cpu_probe(mapped) != 0) {
		printf("CPU probe failed; still attempting GPU access\n");
	}
	(void)gpu_probe(mapped, malloc_bytes, gpu_copy_bytes, !do_release);

	if (do_release) {
		printf("=== -r: releasing mapping ===\n");
		cleanup_mapping();
		return 0;
	}

	if (!exit_after_probe) {
		hold_until_stop();
	} else {
		printf("=== -x: exiting without unmap/deallocate (kernel reclaims on process exit) ===\n");
	}
	printf("Exiting without ubsmem unmap/deallocate/lease_free.\n");
	fflush(NULL);
	_exit(0);
}
