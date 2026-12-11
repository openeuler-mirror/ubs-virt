/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026-2026. All rights reserved.
 * ubs-virt-enpu is licensed under Mulan PSL v2.
 */

#include "dcmi_stub.h"

#include <string.h>
#include <unistd.h>

#include "enpu_dcmi.h"

int g_stub_dcmi_init_return;
int g_stub_dcmi_map_return;
int g_stub_dcmi_list_return;
int g_stub_dcmi_query_return;
int g_stub_dcmi_proc_count;
unsigned long g_stub_dcmi_proc_sizes[MCS_STUB_DCMI_MAX_PROCS];
int g_stub_dcmi_device_count;
int g_stub_dcmi_device_id;
int g_stub_dcmi_query_calls;
int g_stub_dcmi_query_active;
int g_stub_dcmi_query_max_active;
int g_stub_dcmi_query_delay_us;

void reset_dcmi_stub(void)
{
    g_stub_dcmi_init_return = 0;
    g_stub_dcmi_map_return = 0;
    g_stub_dcmi_list_return = 0;
    g_stub_dcmi_query_return = 0;
    g_stub_dcmi_proc_count = 0;
    memset(g_stub_dcmi_proc_sizes, 0, sizeof(g_stub_dcmi_proc_sizes));
    g_stub_dcmi_device_count = 1;
    g_stub_dcmi_device_id = 3;
    __atomic_store_n(&g_stub_dcmi_query_calls, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_stub_dcmi_query_active, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_stub_dcmi_query_max_active, 0, __ATOMIC_RELAXED);
    g_stub_dcmi_query_delay_us = 0;
}

static int stub_query(struct dcmi_proc_mem_info *proc_info, int *proc_num)
{
    int active = __atomic_add_fetch(&g_stub_dcmi_query_active, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_stub_dcmi_query_calls, 1, __ATOMIC_RELAXED);
    int maximum = __atomic_load_n(&g_stub_dcmi_query_max_active, __ATOMIC_RELAXED);
    while (active > maximum && !__atomic_compare_exchange_n(&g_stub_dcmi_query_max_active, &maximum, active, 0,
                                                            __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
    if (g_stub_dcmi_query_delay_us > 0) {
        (void)usleep((useconds_t)g_stub_dcmi_query_delay_us);
    }

    int ret = g_stub_dcmi_query_return;
    if (ret == 0 && (proc_info == NULL || proc_num == NULL)) {
        ret = -1;
    }
    if (ret == 0) {
        *proc_num = g_stub_dcmi_proc_count;
        for (int i = 0; i < g_stub_dcmi_proc_count && i < MCS_STUB_DCMI_MAX_PROCS; ++i) {
            proc_info[i].proc_id = i + 1;
            proc_info[i].proc_mem_usage = g_stub_dcmi_proc_sizes[i];
        }
    }
    __atomic_sub_fetch(&g_stub_dcmi_query_active, 1, __ATOMIC_RELAXED);
    return ret;
}

int dcmi_init(void)
{
    return g_stub_dcmi_init_return;
}

int dcmi_get_card_id_device_id_from_phyid(int *card_id, int *device_id, unsigned int phy_id)
{
    (void)phy_id;
    if (g_stub_dcmi_map_return == 0 && (card_id == NULL || device_id == NULL)) {
        return -1;
    }
    if (g_stub_dcmi_map_return == 0) {
        *card_id = 1;
        *device_id = 2;
    }
    return g_stub_dcmi_map_return;
}

int dcmi_get_device_resource_info(int card_id, int device_id, struct dcmi_proc_mem_info *proc_info, int *proc_num)
{
    (void)card_id;
    (void)device_id;
    return stub_query(proc_info, proc_num);
}

int dcmiv2_init(void)
{
    return g_stub_dcmi_init_return;
}

int dcmiv2_get_device_list(int *device_list, int *device_count, int list_len)
{
    if (g_stub_dcmi_list_return == 0 && (device_list == NULL || device_count == NULL || list_len <= 0)) {
        return -1;
    }
    if (g_stub_dcmi_list_return == 0) {
        *device_count = g_stub_dcmi_device_count;
        if (g_stub_dcmi_device_count > 0) {
            device_list[0] = g_stub_dcmi_device_id;
        }
    }
    return g_stub_dcmi_list_return;
}

int dcmiv2_get_device_proc_mem_info(int device_id, struct dcmi_proc_mem_info *proc_info, int *proc_num)
{
    (void)device_id;
    return stub_query(proc_info, proc_num);
}
