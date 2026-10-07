/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Microchip Technology Inc. and its subsidiaries.
 */

#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <net/if.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <netlink/genl/ctrl.h>
#include <netlink/genl/genl.h>
#include <netlink/netlink.h>

#include "version.h"

#define NAPI_CFG_CONF "/etc/napi-cfg.conf"
#define NAPI_MAX_KV_PAIRS 8

enum {
	CMD_QUEUE_GET = 10,
	CMD_NAPI_GET = 11,
	CMD_NAPI_SET = 14,
};

enum {
	A_QUEUE_ID = 1,
	A_QUEUE_IFINDEX,
	A_QUEUE_TYPE,
	A_QUEUE_NAPI_ID,
	A_QUEUE_MAX = A_QUEUE_NAPI_ID,
};

enum {
	A_NAPI_IFINDEX = 1,
	A_NAPI_ID,
	A_NAPI_IRQ,
	A_NAPI_PID,
	A_NAPI_DEFER_HARD_IRQS,
	A_NAPI_GRO_FLUSH_TIMEOUT,
	A_NAPI_IRQ_SUSPEND_TIMEOUT,
	A_NAPI_THREADED,
	A_NAPI_MAX = A_NAPI_THREADED,
};

enum { QUEUE_RX, QUEUE_TX };

struct napi_key {
	const char *name;
	int napi_attr;
	const char *sysfs;
};

static const struct napi_key keys[] = {
	{ "threaded", A_NAPI_THREADED, "threaded" },
	{ "defer", A_NAPI_DEFER_HARD_IRQS, "napi_defer_hard_irqs" },
	{ "gro", A_NAPI_GRO_FLUSH_TIMEOUT, "gro_flush_timeout" },
};

static struct nl_sock *sk;
static int family;

static const struct napi_key *find_key(const char *name)
{
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		if (!strcmp(keys[i].name, name))
			return &keys[i];
	return NULL;
}

static unsigned long long nla_uint(struct nlattr *a)
{
	if (nla_len(a) == sizeof(__u64))
		return nla_get_u64(a);
	return nla_get_u32(a);
}

struct reply {
	int max;
	bool got;
	unsigned long long val[A_NAPI_MAX + 1];
	bool has[A_NAPI_MAX + 1];
};

static int parse_reply(struct nl_msg *msg, void *arg)
{
	struct reply *r = arg;
	struct nlattr *tb[A_NAPI_MAX + 1];

	if (genlmsg_parse(nlmsg_hdr(msg), 0, tb, r->max, NULL))
		return NL_SKIP;
	for (int i = 1; i <= r->max; i++) {
		r->has[i] = tb[i] != NULL;
		if (tb[i])
			r->val[i] = nla_uint(tb[i]);
	}
	r->got = true;
	return NL_OK;
}

static int transact(int cmd, void (*fill)(struct nl_msg *, void *), void *arg, struct reply *r)
{
	struct nl_msg *msg = nlmsg_alloc();
	int err;

	if (!msg)
		return -ENOMEM;
	if (!genlmsg_put(msg, NL_AUTO_PORT, NL_AUTO_SEQ, family, 0, 0, cmd, 1)) {
		nlmsg_free(msg);
		return -ENOMEM;
	}
	fill(msg, arg);
	if (r) {
		memset(r->has, 0, sizeof(r->has));
		r->got = false;
		nl_socket_modify_cb(sk, NL_CB_VALID, NL_CB_CUSTOM, parse_reply, r);
	} else {
		nl_socket_modify_cb(sk, NL_CB_VALID, NL_CB_DEFAULT, NULL, NULL);
	}
	err = nl_send_auto(sk, msg);
	nlmsg_free(msg);
	if (err < 0)
		return err;
	if (r) {
		err = nl_recvmsgs_default(sk);
		if (err < 0)
			return err;
		if (!r->got)
			return -ENOENT;
	}
	return nl_wait_for_ack(sk);
}

struct queue_req {
	int ifindex;
	int type;
	int id;
};

static void fill_queue(struct nl_msg *msg, void *arg)
{
	struct queue_req *q = arg;

	nla_put_u32(msg, A_QUEUE_ID, q->id);
	nla_put_u32(msg, A_QUEUE_IFINDEX, q->ifindex);
	nla_put_u32(msg, A_QUEUE_TYPE, q->type);
}

static int queue_napi(int ifindex, int type, int id, unsigned int *napi)
{
	struct queue_req q = { ifindex, type, id };
	struct reply r = { .max = A_QUEUE_MAX };
	int err = transact(CMD_QUEUE_GET, fill_queue, &q, &r);

	if (err)
		return err;
	if (!r.has[A_QUEUE_NAPI_ID])
		return -ENOENT;
	*napi = r.val[A_QUEUE_NAPI_ID];
	return 0;
}

static void fill_napi_id(struct nl_msg *msg, void *arg)
{
	nla_put_u32(msg, A_NAPI_ID, *(unsigned int *)arg);
}

struct napi_set {
	unsigned int id;
	int nkv;
	const struct napi_key *key[NAPI_MAX_KV_PAIRS];
	unsigned long long val[NAPI_MAX_KV_PAIRS];
};

static void fill_napi_set(struct nl_msg *msg, void *arg)
{
	struct napi_set *s = arg;

	nla_put_u32(msg, A_NAPI_ID, s->id);
	for (int i = 0; i < s->nkv; i++)
		nla_put_u32(msg, s->key[i]->napi_attr, s->val[i]);
}

static int ifup(const char *dev)
{
	struct ifreq ifr = { 0 };
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	int err = 0;

	if (fd < 0)
		return -errno;
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", dev);
	if (ioctl(fd, SIOCGIFFLAGS, &ifr) < 0) {
		err = -errno;
	} else if (!(ifr.ifr_flags & IFF_UP)) {
		ifr.ifr_flags |= IFF_UP;
		if (ioctl(fd, SIOCSIFFLAGS, &ifr) < 0)
			err = -errno;
	}
	close(fd);
	return err;
}

static int show(const char *dev)
{
	int ifindex = if_nametoindex(dev);
	static const char *names[] = { "rx", "tx" };

	if (!ifindex) {
		fprintf(stderr, "%s: no such device\n", dev);
		return -ENODEV;
	}
	for (int type = QUEUE_RX; type <= QUEUE_TX; type++) {
		for (int id = 0;; id++) {
			struct reply r = { .max = A_NAPI_MAX };
			unsigned int napi;

			if (queue_napi(ifindex, type, id, &napi))
				break;
			if (transact(CMD_NAPI_GET, fill_napi_id, &napi, &r))
				break;
			printf("%s %s%d: napi %u", dev, names[type], id, napi);
			if (r.has[A_NAPI_IRQ])
				printf(" irq %llu", r.val[A_NAPI_IRQ]);
			if (r.has[A_NAPI_PID])
				printf(" pid %llu", r.val[A_NAPI_PID]);
			for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++)
				if (r.has[keys[k].napi_attr])
					printf(" %s %llu", keys[k].name, r.val[keys[k].napi_attr]);
			printf("\n");
		}
	}
	return 0;
}

static int set_sysfs(const char *dev, const struct napi_key *key, const char *val)
{
	char path[320];
	FILE *f;
	int err = 0;

	snprintf(path, sizeof(path), "/sys/class/net/%s/%s", dev, key->sysfs);
	f = fopen(path, "w");
	if (!f || fprintf(f, "%s\n", val) < 0)
		err = -errno;
	if (f && fclose(f))
		err = -errno;
	if (err)
		fprintf(stderr, "%s: %s\n", path, strerror(-err));
	return err;
}

static int apply(const char *dev, int argc, char **argv)
{
	const char *queue = argv[0];
	struct napi_set s = { 0 };
	bool all, sysfs;
	int ifindex, type, err, nargs;

	sysfs = find_key(queue) != NULL;
	if (sysfs) {
		if (argc % 2)
			goto usage;
		for (int i = 0; i < argc; i += 2)
			if (!find_key(argv[i]))
				goto usage;
		for (int i = 0; i < argc; i += 2) {
			err = set_sysfs(dev, find_key(argv[i]), argv[i + 1]);
			if (err)
				return err;
		}
		return 0;
	}

	all = queue[strlen(queue) - 1] == '*';
	if (!strncmp(queue, "rx", 2))
		type = QUEUE_RX;
	else if (!strncmp(queue, "tx", 2))
		type = QUEUE_TX;
	else
		goto usage;
	nargs = argc - 1;
	if (nargs < 2 || nargs % 2 || nargs / 2 > NAPI_MAX_KV_PAIRS)
		goto usage;
	for (int i = 1; i < argc; i += 2) {
		s.key[s.nkv] = find_key(argv[i]);
		if (!s.key[s.nkv])
			goto usage;
		s.val[s.nkv++] = strtoull(argv[i + 1], NULL, 0);
	}

	err = ifup(dev);
	if (err) {
		fprintf(stderr, "%s: cannot bring up: %s\n", dev, strerror(-err));
		return err;
	}
	ifindex = if_nametoindex(dev);
	for (int id = 0;; id++) {
		err = queue_napi(ifindex, type, id, &s.id);
		if (err) {
			if (id)
				return 0;
			fprintf(stderr, "%s: no %s NAPI\n", dev, queue);
			return err;
		}
		err = transact(CMD_NAPI_SET, fill_napi_set, &s, NULL);
		if (err) {
			fprintf(stderr, "%s: napi-set %u: %s\n", dev, s.id, nl_geterror(err));
			return err;
		}
		if (!all)
			return 0;
	}

usage:
	fprintf(stderr, "%s: bad setting for %s\n", dev, queue);
	return -EINVAL;
}

static bool is_conduit(const char *dev)
{
	char path[320];
	struct stat st;

	snprintf(path, sizeof(path), "/sys/class/net/%s/dsa", dev);
	return !stat(path, &st);
}

static int apply_matching(const char *pattern, int argc, char **argv)
{
	bool conduit = !strcmp(pattern, "conduit");
	struct dirent *e;
	int ret = 0, n = 0;
	DIR *d;

	d = opendir("/sys/class/net");
	if (!d)
		return -errno;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		if (conduit ? !is_conduit(e->d_name) : fnmatch(pattern, e->d_name, 0))
			continue;
		n++;
		if (apply(e->d_name, argc, argv))
			ret = -EINVAL;
	}
	closedir(d);
	if (!n)
		fprintf(stderr, "%s: no matching device\n", pattern);
	return ret;
}

static int apply_file(const char *path)
{
	char line[512];
	int ret = 0;
	FILE *f;

	f = fopen(path, "r");
	if (!f) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		return -errno;
	}
	while (fgets(line, sizeof(line), f)) {
		char *argv[20];
		int argc = 0;

		for (char *t = strtok(line, " \t\n"); t && argc < 20; t = strtok(NULL, " \t\n")) {
			if (t[0] == '#')
				break;
			argv[argc++] = t;
		}
		if (argc < 3)
			continue;
		if (apply_matching(argv[0], argc - 1, argv + 1))
			ret = -EINVAL;
	}
	fclose(f);
	return ret;
}

static void usage(const char *prog)
{
	fprintf(stderr,
		"usage: %s [-f FILE]                        apply FILE (default %s)\n"
		"       %s DEV                              show the NAPIs of DEV's queues\n"
		"       %s DEV rx|tx|rx*|tx* KEY VAL ...    set the NAPI of queue 0 or of all queues\n"
		"       %s DEV KEY VAL ...                  set the device wide sysfs value\n"
		"       %s -v|--version                     print the tool version\n"
		"KEY is threaded, defer or gro (ns). DEV may be a pattern or \"conduit\" (DSA conduits).\n",
		prog, NAPI_CFG_CONF, prog, prog, prog, prog);
}

int main(int argc, char **argv)
{
	int err;

	if (argc == 2 && (!strcmp(argv[1], "-v") || !strcmp(argv[1], "--version"))) {
		printf("napi-cfg version: %s\n", gGIT_VERSION);
		return 0;
	}

	sk = nl_socket_alloc();
	if (!sk || genl_connect(sk)) {
		fprintf(stderr, "cannot open a generic netlink socket\n");
		return 1;
	}
	family = genl_ctrl_resolve(sk, "netdev");
	if (family < 0) {
		fprintf(stderr, "no netdev netlink family: %s\n", nl_geterror(family));
		return 1;
	}

	if (argc == 1)
		err = apply_file(NAPI_CFG_CONF);
	else if (!strcmp(argv[1], "-f") && argc == 3)
		err = apply_file(argv[2]);
	else if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))
		return usage(argv[0]), 0;
	else if (argc == 2)
		err = show(argv[1]);
	else
		err = apply_matching(argv[1], argc - 2, argv + 2);

	nl_socket_free(sk);
	return err ? 1 : 0;
}
