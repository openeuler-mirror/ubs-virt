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

#include <stddef.h>

#include "mcs_config.h"
#include "mcs_dcmi.h"
#include "mem_limiter.h"

#define MB_TO_B (1024UL * 1024UL)

size_t get_mem_limit_quota(void)
{
    return (size_t)g_mcs_config.memory_quota * MB_TO_B;
}

int get_mem_used(size_t *used)
{
    if (used == NULL) {
        return -1;
    }
    return mcs_dcmi_get_used(used);
}
