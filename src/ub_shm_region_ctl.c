/*
 * ub_shm_region_ctl.c - create/delete/show UBS shared memory regions
 *
 * %W% %@%
 *
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * Distributed under the FSF GPL with
 * additional restriction that results may published only if
 * (1) the benchmark is unmodified, and
 * (2) the version in the sccsid below is included in the report.
 *
 * Usage:
 *   ub_shm_region_ctl create -c cluster.conf
 *   ub_shm_region_ctl delete -c cluster.conf
 *   ub_shm_region_ctl show -n affinity_0
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "bench.h"
#include "lib_mem_ub.h"

#define SUCCESS 0
#define ERROR 1

#define MAX_LINE 1024
#define MAX_CONFIG_REGIONS 32

/* Node list loaded from the first "nodes = ..." line of the config file */
static char global_nodes[MAX_REGION_NODE_NUM][MAX_HOST_NAME_DESC_LENGTH];
static int global_node_num = 0;

/* One "[section]" block of the config file */
struct region_cfg {
	char name[MAX_REGION_NAME_DESC_LENGTH];
	char hosts[MAX_REGION_NODE_NUM][MAX_HOST_NAME_DESC_LENGTH];
	int host_num;
	int affinity[MAX_REGION_NODE_NUM];
	int affinity_num;
};

static void usage(const char *prog)
{
	printf("UB shared memory region control tool v1.0\n\n"
	       "Usage: %s <command> [options]\n\n"
	       "Commands:\n"
	       "  create    create regions from a config file (default: ./cluster.conf)\n"
	       "  delete    delete regions from a config file (default: ./cluster.conf)\n"
	       "  show      show details of one region\n\n"
	       "Options:\n"
	       "  -c, --config <file>       config file path (for create/delete)\n"
	       "  -n, --name <region_name>  region name (for show)\n"
	       "  -v, --verbose             print UBSM INFO logs (off by default)\n"
	       "  -h, --help                show this help message\n\n"
	       "Config file example:\n"
	       "  nodes = nodeA, nodeB, nodeC, nodeD\n\n"
	       "  [cluster_west]\n"
	       "  regions = nodeA, 1, 3\n"
	       "  affinity = 0-2,4\n\n"
	       "  [cluster_east]\n"
	       "  affinity = 3,5-6\n\n"
	       "Examples:\n"
	       "  %s create -c cluster.conf\n"
	       "  %s delete -c cluster.conf\n"
	       "  %s show -n affinity_0\n",
	       prog, prog, prog, prog);
}

/* Remove all whitespace in place */
static void strip_spaces(char *s)
{
	char *p = s, *q = s;

	while (*p) {
		if (!isspace((unsigned char)*p))
			*q++ = *p;
		p++;
	}
	*q = '\0';
}

static int is_digits(const char *s)
{
	if (*s == '\0')
		return 0;
	while (*s) {
		if (!isdigit((unsigned char)*s))
			return 0;
		s++;
	}
	return 1;
}

static int add_host(char hosts[][MAX_HOST_NAME_DESC_LENGTH], int *host_num,
		    const char *name)
{
	if (*host_num >= MAX_REGION_NODE_NUM) {
		fprintf(stderr, "too many hosts, max %d\n", MAX_REGION_NODE_NUM);
		return ERROR;
	}
	if (strlen(name) >= MAX_HOST_NAME_DESC_LENGTH) {
		fprintf(stderr, "host name [%s] exceeds max length %d\n",
			name, MAX_HOST_NAME_DESC_LENGTH);
		return ERROR;
	}
	strcpy(hosts[*host_num], name);
	(*host_num)++;
	return SUCCESS;
}

/* Callback for a token of the "nodes = ..." header line */
static int nodes_token_cb(char *token, void *arg)
{
	(void)arg; /* unused */
	return add_host(global_nodes, &global_node_num, token);
}

/* Callback for a "regions" token: node name, numeric index, or "all" */
static int regions_token_cb(char *token, void *arg)
{
	struct region_cfg *cfg = (struct region_cfg *)arg;

	if (strcmp(token, "all") == 0) {
		for (int i = 0; i < global_node_num; i++) {
			if (add_host(cfg->hosts, &cfg->host_num, global_nodes[i]) != SUCCESS)
				return ERROR;
		}
		return SUCCESS;
	}
	if (is_digits(token)) {
		int index = atoi(token);

		if (index < 0 || index >= global_node_num) {
			fprintf(stderr, "region [%s] node index out of range: %d\n",
				cfg->name, index);
			return ERROR;
		}
		return add_host(cfg->hosts, &cfg->host_num, global_nodes[index]);
	}
	return add_host(cfg->hosts, &cfg->host_num, token);
}

/* Callback for an "affinity" token: single index or range such as "0-2" */
static int affinity_token_cb(char *token, void *arg)
{
	struct region_cfg *cfg = (struct region_cfg *)arg;
	char *dash = strchr(token, '-');
	int start, end;

	if (dash != NULL) {
		*dash = '\0';
		if (!is_digits(token) || !is_digits(dash + 1)) {
			fprintf(stderr, "region [%s] bad affinity entry: %s\n",
				cfg->name, token);
			return ERROR;
		}
		start = atoi(token);
		end = atoi(dash + 1);
	} else {
		if (!is_digits(token)) {
			fprintf(stderr, "region [%s] bad affinity entry: %s\n",
				cfg->name, token);
			return ERROR;
		}
		start = end = atoi(token);
	}
	for (int i = start; i <= end; i++) {
		if (cfg->affinity_num >= MAX_REGION_NODE_NUM) {
			fprintf(stderr, "region [%s] too many affinity entries\n",
				cfg->name);
			return ERROR;
		}
		cfg->affinity[cfg->affinity_num++] = i;
	}
	return SUCCESS;
}

/* Split a comma-separated value string, invoking cb for each token */
static int split_commas(char *value, int (*cb)(char *token, void *arg),
			void *arg)
{
	char *tok, *saveptr = NULL;

	for (tok = strtok_r(value, ",", &saveptr); tok != NULL;
	     tok = strtok_r(NULL, ",", &saveptr)) {
		if (cb(tok, arg) != SUCCESS)
			return ERROR;
	}
	return SUCCESS;
}

/* Finish one section: default its member hosts to all nodes */
static int close_section(struct region_cfg *cfg, struct region_cfg *regions,
			 int *region_num)
{
	if (cfg->name[0] == '\0')
		return SUCCESS;
	if (cfg->host_num == 0) {
		for (int i = 0; i < global_node_num; i++) {
			if (add_host(cfg->hosts, &cfg->host_num, global_nodes[i]) != SUCCESS)
				return ERROR;
		}
	}
	if (*region_num >= MAX_CONFIG_REGIONS) {
		fprintf(stderr, "too many sections in config file, max %d\n",
			MAX_CONFIG_REGIONS);
		return ERROR;
	}
	regions[(*region_num)++] = *cfg;
	cfg->name[0] = '\0';
	return SUCCESS;
}

/*
 * Parse the config file: a mandatory "nodes = ..." header line followed by
 * one "[section]" block per region with optional "regions" and "affinity"
 * keys. A section without "regions" covers all nodes.
 */
static int parse_config(const char *path, struct region_cfg *regions,
			int *region_num)
{
	FILE *f = fopen(path, "r");
	char line[MAX_LINE];
	struct region_cfg cur;
	char *eq;

	if (f == NULL) {
		fprintf(stderr, "error: cannot open config file: %s\n", path);
		return ERROR;
	}

	/* First line defines the global node list */
	if (fgets(line, sizeof(line), f) == NULL ||
	    strncmp(line, "nodes", 5) != 0 || (eq = strchr(line, '=')) == NULL) {
		fprintf(stderr, "error: config file must start with \"nodes = ...\"\n");
		fclose(f);
		return ERROR;
	}
	strip_spaces(eq + 1);
	if (split_commas(eq + 1, nodes_token_cb, NULL) != SUCCESS) {
		fclose(f);
		return ERROR;
	}

	memset(&cur, 0, sizeof(cur));
	while (fgets(line, sizeof(line), f) != NULL) {
		strip_spaces(line);
		if (line[0] == '\0' || line[0] == '#' || line[0] == ';')
			continue;

		if (line[0] == '[' && line[strlen(line) - 1] == ']') {
			if (close_section(&cur, regions, region_num) != SUCCESS) {
				fclose(f);
				return ERROR;
			}
			line[strlen(line) - 1] = '\0';
			if (strlen(line + 1) >= MAX_REGION_NAME_DESC_LENGTH) {
				fprintf(stderr, "region name [%s] exceeds max length %d\n",
					line + 1, MAX_REGION_NAME_DESC_LENGTH);
				fclose(f);
				return ERROR;
			}
			memset(&cur, 0, sizeof(cur));
			strcpy(cur.name, line + 1);
		} else if (strncmp(line, "regions", 7) == 0 &&
			   (eq = strchr(line, '=')) != NULL) {
			if (split_commas(eq + 1, regions_token_cb, &cur) != SUCCESS) {
				fclose(f);
				return ERROR;
			}
		} else if (strncmp(line, "affinity", 8) == 0 &&
			   (eq = strchr(line, '=')) != NULL) {
			if (split_commas(eq + 1, affinity_token_cb, &cur) != SUCCESS) {
				fclose(f);
				return ERROR;
			}
		}
	}
	fclose(f);

	if (close_section(&cur, regions, region_num) != SUCCESS)
		return ERROR;
	if (*region_num == 0) {
		fprintf(stderr, "error: no region definition found in config file\n");
		return ERROR;
	}
	return SUCCESS;
}

/* Build region attributes from config, validating host count and affinity
 * indexes. Returns ERROR without touching UBSM on bad config. */
static int build_region_attr(const struct region_cfg *cfg,
			     ubsmem_region_attributes_t *attr)
{
	memset(attr, 0, sizeof(*attr));
	attr->host_num = cfg->host_num;
	for (int i = 0; i < cfg->host_num; i++) {
		strcpy(attr->hosts[i].host_name, cfg->hosts[i]);
		attr->hosts[i].affinity = false;
	}
	for (int i = 0; i < cfg->affinity_num; i++) {
		int index = cfg->affinity[i];

		if (index < 0 || index >= attr->host_num) {
			fprintf(stderr, "region [%s] affinity index out of range: %d (host count %d)\n",
				cfg->name, index, attr->host_num);
			return ERROR;
		}
		attr->hosts[index].affinity = true;
	}
	return SUCCESS;
}

static void print_int_list(const int *vals, int num)
{
	printf("[");
	for (int i = 0; i < num; i++)
		printf("%s%d", i ? ", " : "", vals[i]);
	printf("]");
}

static int cmd_create(const char *config_path)
{
	struct region_cfg regions[MAX_CONFIG_REGIONS];
	int region_num = 0;
	int status = SUCCESS;

	if (parse_config(config_path, regions, &region_num) != SUCCESS)
		return ERROR;

	for (int i = 0; i < region_num; i++) {
		ubsmem_region_attributes_t attr;
		int ret;

		if (build_region_attr(&regions[i], &attr) != SUCCESS) {
			status = ERROR;
			continue;
		}
		ret = ubsmem_create_region(regions[i].name, 0, &attr);
		if (ret != UBSM_OK) {
			printf("create \"%s\" failed, ret: %d\n", regions[i].name, ret);
			status = ERROR;
		} else {
			printf("create \"%s\" success: ", regions[i].name);
			print_int_list(regions[i].affinity, regions[i].affinity_num);
			printf("\n");
		}
	}
	return status;
}

static int cmd_delete(const char *config_path)
{
	struct region_cfg regions[MAX_CONFIG_REGIONS];
	int region_num = 0;
	int status = SUCCESS;

	if (parse_config(config_path, regions, &region_num) != SUCCESS)
		return ERROR;

	for (int i = 0; i < region_num; i++) {
		ubsmem_region_attributes_t attr;
		int ret;

		if (build_region_attr(&regions[i], &attr) != SUCCESS) {
			status = ERROR;
			continue;
		}
		ret = ubsmem_destroy_region(regions[i].name);
		if (ret != UBSM_OK) {
			printf("delete \"%s\" failed, ret: %d\n", regions[i].name, ret);
			status = ERROR;
		} else {
			printf("delete \"%s\" success: ", regions[i].name);
			print_int_list(regions[i].affinity, regions[i].affinity_num);
			printf("\n");
		}
	}
	return status;
}

static int cmd_show(const char *region_name)
{
	ubsmem_region_desc_t desc;

	if (ubsmem_lookup_region(region_name, &desc) != UBSM_OK) {
		fprintf(stderr, "ubsmem_lookup_region(\"%s\") failed\n", region_name);
		return ERROR;
	}

	printf("\n========== Region Details ==========\n");
	printf("Name:       %s\n", desc.region_name);
	printf("Size:       %zu bytes", desc.size);
	if (desc.size >= (1ULL << 30))
		printf(" (%zu GB)", desc.size >> 30);
	else if (desc.size >= (1ULL << 20))
		printf(" (%zu MB)", desc.size >> 20);
	else if (desc.size >= (1ULL << 10))
		printf(" (%zu KB)", desc.size >> 10);
	printf("\n");
	printf("Host count: %d\n", desc.region_attr.host_num);

	for (int j = 0; j < desc.region_attr.host_num; j++) {
		printf("  [%d] host_name=%s, affinity=%s\n", j,
		       desc.region_attr.hosts[j].host_name,
		       desc.region_attr.hosts[j].affinity ? "true" : "false");
	}
	return SUCCESS;
}

int main(int argc, char *argv[])
{
	const char *config_path = "cluster.conf";
	const char *region_name = NULL;
	const char *cmd;
	bool verbose = false;
	int name_specified = 0;
	int i;

	if (argc < 2) {
		usage(argv[0]);
		return ERROR;
	}
	cmd = argv[1];

	for (i = 2; i < argc; i++) {
		if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			usage(argv[0]);
			return SUCCESS;
		} else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0) {
			verbose = true;
		} else if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--config") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "error: --config requires a file path argument\n");
				return ERROR;
			}
			config_path = argv[++i];
		} else if (strcmp(argv[i], "-n") == 0 || strcmp(argv[i], "--name") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "error: --name requires a region name argument\n");
				return ERROR;
			}
			region_name = argv[++i];
			name_specified = 1;
		} else {
			fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
			usage(argv[0]);
			return ERROR;
		}
	}

	if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0) {
		usage(argv[0]);
		return SUCCESS;
	}
	if (strcmp(cmd, "create") != 0 && strcmp(cmd, "delete") != 0 &&
	    strcmp(cmd, "show") != 0) {
		fprintf(stderr, "error: unknown command '%s'\n", cmd);
		usage(argv[0]);
		return ERROR;
	}
	if (strcmp(cmd, "show") == 0 && !name_specified) {
		fprintf(stderr, "error: show requires -n <region_name>\n");
		usage(argv[0]);
		return ERROR;
	}

	if (ub_set_log(verbose) != SUCCESS) {
		fprintf(stderr, "error: ubsmem_set_logger_level failed\n");
		return ERROR;
	}

	if (ub_init_mem() != SUCCESS)
		return ERROR;

	int status = ERROR;

	if (strcmp(cmd, "create") == 0) {
		status = cmd_create(config_path);
	} else if (strcmp(cmd, "delete") == 0) {
		status = cmd_delete(config_path);
	} else { /* show */
		status = cmd_show(region_name);
	}

	if (ub_finalize_mem() != SUCCESS)
		status = ERROR;
	return status;
}
