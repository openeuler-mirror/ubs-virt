/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026-2026. All rights reserved.
 * ubs-virt-enpu is licensed under Mulan PSL v2.
 * You can use this software according to the terms and conditions of the Mulan PSL v2.
 * You may obtain a copy of Mulan PSL v2 at:
 *          http://license.coscl.org.cn/MulanPSL2
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
 * EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
 * MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
 * See the Mulan PSL v2 for more details.
 */

#ifndef __COMMON_MEM_LIMITER_H__
#define __COMMON_MEM_LIMITER_H__

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>

#if defined(__cplusplus)
extern "C" {
#endif

/* Memory usage and quota describe the aggregate usage of the current vNPU. */
extern size_t get_mem_limit_quota(void);
extern int get_mem_used(size_t *used);

extern int memory_limiter_init(void);
extern int guard_memory(size_t requested);
extern bool memory_check(size_t requested);

#if defined(__cplusplus)
}
#endif

#endif /* __COMMON_MEM_LIMITER_H__ */
