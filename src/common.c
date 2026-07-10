/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2020 Microchip Corporation
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "common.h"
#include "version.h"

int mchp_handle_platform(int *argc, char ***argv, void (*help)(void))
{
	mchp_parse_platform_arg(argc, argv);

	if (!*argc || strcmp((*argv)[0], "--help") == 0) {
		help();
		return 1;
	}

	if (strcmp((*argv)[0], "platforms") == 0)
		return mchp_list_platforms(MCHP_QOS_NETLINK) < 0 ? 1 : 0;

	if (strcmp((*argv)[0], "set-default") == 0) {
		if (*argc < 2) {
			fprintf(stderr, "set-default: missing platform name\n");
			return 1;
		}
		return mchp_set_default_platform(MCHP_QOS_NETLINK, (*argv)[1]) < 0 ? 1 : 0;
	}

	return -1;
}

void mchp_version_check(int argc, char *argv[], const char *prog)
{
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-v") == 0 ||
		    strcmp(argv[i], "--version") == 0) {
			printf("%s version: %s\n", prog, gGIT_VERSION);
			exit(0);
		}
	}
}

static const char *g_platform;

void mchp_platform_set(const char *platform)
{
	g_platform = platform;
}

const char *mchp_platform_get(void)
{
	return g_platform;
}

int mchp_platform_put(struct nl_msg *msg)
{
	if (!g_platform)
		return 0;
	return nla_put_string(msg, MCHP_GENL_ATTR_PLATFORM_NAME, g_platform);
}

int mchp_genl_start(const char *family_name, uint8_t cmd,
		    uint8_t version, struct nl_sock **skp,
		    struct nl_msg **msgp)
{
	int err, family_id;

	*skp = nl_socket_alloc();
	if (!*skp) {
		printf("nl_socket_alloc() failed\n");
		return -1;
	}

	err = genl_connect(*skp);
	if (err < 0) {
		printf("genl_connect() failed\n");
		goto err_free_socket;
	}

	err = genl_ctrl_resolve(*skp, family_name);
	if (err < 0) {
		printf("genl_ctrl_resolve() failed family name: '%s'\n",
		       family_name);
		goto err_free_socket;
	}
	family_id = err;

	*msgp = nlmsg_alloc();
	if (!*msgp) {
		printf("nlmsg_alloc() failed\n");
		err = -1;
		goto err_free_socket;
	}

	if (!genlmsg_put(*msgp,
			 NL_AUTO_PORT,
			 NL_AUTO_SEQ,
			 family_id,
			 0,
			 NLM_F_REQUEST | NLM_F_ACK,
			 cmd,
			 version)) {
		printf("genlmsg_put() failed\n");
		goto nla_put_failure;
	}

	if (mchp_platform_put(*msgp) < 0) {
		printf("failed to set platform attribute\n");
		goto nla_put_failure;
	}

	return 0;

nla_put_failure:
	nlmsg_free(*msgp);

err_free_socket:
	nl_socket_free(*skp);
	return err;
}

void mchp_parse_platform_arg(int *argc, char ***argv)
{
	if (*argc < 2)
		return;

	const char *a = (*argv)[0];

	if (strcmp(a, "-p") == 0 || strcmp(a, "--platform") == 0) {
		mchp_platform_set((*argv)[1]);
		(*argv) += 2;
		(*argc) -= 2;
	}
}

static struct nla_policy mchp_platforms_policy[MCHP_GENL_ATTR_END] = {
	[MCHP_GENL_ATTR_PLATFORMS] = { .type = NLA_NESTED },
	[MCHP_GENL_ATTR_PLATFORM_ITEM] = { .type = NLA_NESTED },
	[MCHP_GENL_ATTR_PLATFORM_NAME] = { .type = NLA_STRING },
};

static int mchp_platforms_cb(struct nl_msg *msg, void *arg)
{
	struct genlmsghdr *hdr = nlmsg_data(nlmsg_hdr(msg));
	struct nlattr *attrs[MCHP_GENL_ATTR_END];
	struct nlattr *plats, *item;
	int rem, err;

	err = nla_parse(attrs, MCHP_GENL_ATTR_END - 1,
			genlmsg_attrdata(hdr, 0),
			genlmsg_attrlen(hdr, 0), mchp_platforms_policy);
	if (err) {
		printf("nla_parse failed: %d\n", err);
		return NL_STOP;
	}

	plats = attrs[MCHP_GENL_ATTR_PLATFORMS];
	if (!plats) {
		printf("(no MCHP_GENL_ATTR_PLATFORMS in reply)\n");
		return NL_STOP;
	}

	nla_for_each_nested(item, plats, rem) {
		struct nlattr *child[MCHP_GENL_ATTR_END];

		if (nla_parse_nested(child, MCHP_GENL_ATTR_END - 1, item,
				     mchp_platforms_policy))
			continue;
		if (child[MCHP_GENL_ATTR_PLATFORM_NAME])
			printf("%s\n",
			       nla_get_string(child[MCHP_GENL_ATTR_PLATFORM_NAME]));
	}
	return NL_OK;
}

int mchp_list_platforms(const char *family_name)
{
	struct nl_sock *sk;
	struct nl_msg *msg;
	int rc;

	rc = mchp_genl_start(family_name, MCHP_GENL_GET_PLATFORMS, 1,
			     &sk, &msg);
	if (rc < 0)
		return rc;

	nl_socket_modify_cb(sk, NL_CB_VALID, NL_CB_CUSTOM,
			    mchp_platforms_cb, NULL);

	rc = nl_send_auto(sk, msg);
	if (rc < 0) {
		printf("nl_send_auto() failed: %d (%s)\n", rc, nl_geterror(rc));
		goto out;
	}

	rc = nl_recvmsgs_default(sk);
	if (rc < 0)
		printf("nl_recvmsgs_default() failed: %d (%s)\n", rc,
		       nl_geterror(rc));

out:
	nlmsg_free(msg);
	nl_socket_free(sk);
	return rc;
}

int mchp_set_default_platform(const char *family_name, const char *platform)
{
	struct nl_sock *sk;
	struct nl_msg *msg;
	int rc;

	rc = mchp_genl_start(family_name, MCHP_GENL_SET_DEFAULT_PLATFORM, 1,
			     &sk, &msg);
	if (rc < 0)
		return rc;

	rc = nla_put_string(msg, MCHP_GENL_ATTR_PLATFORM_NAME, platform);
	if (rc < 0) {
		fprintf(stderr, "nla_put failed: %d\n", rc);
		goto out;
	}

	rc = nl_send_auto(sk, msg);
	if (rc < 0) {
		fprintf(stderr, "nl_send_auto() failed: %d (%s)\n", rc,
			nl_geterror(rc));
		goto out;
	}

	rc = nl_recvmsgs_default(sk);
	if (rc < 0)
		fprintf(stderr, "nl_recvmsgs_default() failed: %d (%s)\n",
			rc, nl_geterror(rc));

out:
	nlmsg_free(msg);
	nl_socket_free(sk);
	return rc;
}
