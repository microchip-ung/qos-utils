/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2020 Microchip Corporation
 */

#ifndef _COMMON_H_
#define _COMMON_H_

#include <stdbool.h>
#include <stdint.h>
#include <inttypes.h>
#include <netlink/genl/genl.h>
#include <netlink/genl/ctrl.h>
#include "kernel_types.h"
#include "mchp_ui_qos.h"

/* Make debugging of user interface possible
 * by faking an ok return when running on a PC */
#if defined(__i386__) || defined(__x86_64__)
#define RETURN_IF_PC return 0
#else
#define RETURN_IF_PC
#endif

/* COUNT_OF() is more type safe than traditional ARRAY_SIZE() */
#define COUNT_OF(x) ((sizeof(x)/sizeof(0[x])) / ((size_t)(!(sizeof(x) % sizeof(0[x])))))

int mchp_genl_start(const char *family_name, uint8_t cmd,
		       uint8_t version, struct nl_sock **skp,
		       struct nl_msg **msgp);

void mchp_version_check(int argc, char *argv[], const char *prog);

void mchp_platform_set(const char *platform);
const char *mchp_platform_get(void);
int mchp_platform_put(struct nl_msg *msg);
void mchp_parse_platform_arg(int *argc, char ***argv);
int mchp_list_platforms(const char *family_name);
int mchp_set_default_platform(const char *family_name, const char *platform);
int mchp_handle_platform(int *argc, char ***argv, void (*help)(void));

#endif /* _COMMON_H_ */
