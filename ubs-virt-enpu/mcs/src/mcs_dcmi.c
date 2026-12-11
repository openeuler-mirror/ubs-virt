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

#include "mcs_dcmi.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "enpu_dcmi.h"
#include "mcs_log.h"
#include "mcs_rtapi.h"
#include "runtime_hook.h"
#include "securec.h"

#define MCS_SOC_VERSION_SIZE 50
#define MCS_DCMI_MAX_PIDS 64
#define MCS_DCMI_MAX_DEVICES 64

typedef enum
{
    MCS_SOC_ASCEND_950 = 0,
    MCS_SOC_ASCEND_910 = 1,
} mcs_soc_version_t;

typedef struct {
    int logic_id;
    int card_id;
    int device_id;
    uint8_t soc_version;
    uint64_t used_bytes;
    int result;
    atomic_uint references;
} mcs_mem_info_args_t;

static int g_dcmi_logic_id = -1;
static int g_dcmi_card_id = -1;
static int g_dcmi_device_id = -1;
static uint8_t g_dcmi_soc_version = MCS_SOC_ASCEND_910;

static const enpu_dcmi_api_t *mcs_dcmi_get_api(const char **error)
{
#ifdef MCS_DCMI_TEST_STUBS
    static const enpu_dcmi_api_t stub = {
        .dcmi_init = dcmi_init,
        .dcmi_get_device_resource_info = dcmi_get_device_resource_info,
        .dcmi_get_card_id_device_id_from_phyid = dcmi_get_card_id_device_id_from_phyid,
        .dcmiv2_init = dcmiv2_init,
        .dcmiv2_get_device_list = dcmiv2_get_device_list,
        .dcmiv2_get_device_proc_mem_info = dcmiv2_get_device_proc_mem_info,
    };
    (void)error;
    return &stub;
#else
    return enpu_dcmi_get_api(error);
#endif
}

static int mcs_dcmi_query_hbm_usage(int logic_id, int card_id, int device_id, uint8_t soc_version, uint64_t *used_bytes)
{
    if (used_bytes == NULL) {
        return -EINVAL;
    }
    *used_bytes = 0;
    const enpu_dcmi_api_t *api = mcs_dcmi_get_api(NULL);
    if (api == NULL) {
        return -ENOSYS;
    }

    struct dcmi_proc_mem_info processes[MCS_DCMI_MAX_PIDS];
    if (memset_s(processes, sizeof(processes), 0, sizeof(processes)) != 0) {
        return -EIO;
    }
    int count = MCS_DCMI_MAX_PIDS;
    int ret;
    if (soc_version == MCS_SOC_ASCEND_950) {
        if (logic_id < 0 || api->dcmiv2_get_device_proc_mem_info == NULL) {
            return -ENOSYS;
        }
        ret = api->dcmiv2_get_device_proc_mem_info(logic_id, processes, &count);
    } else {
        if (card_id < 0 || device_id < 0 || api->dcmi_get_device_resource_info == NULL) {
            return -ENOSYS;
        }
        ret = api->dcmi_get_device_resource_info(card_id, device_id, processes, &count);
    }
    if (ret != 0) {
        return ret;
    }
    if (count < 0 || count >= MCS_DCMI_MAX_PIDS) {
        return -EMSGSIZE;
    }

    uint64_t sum = 0;
    for (int i = 0; i < count; ++i) {
        uint64_t bytes = (uint64_t)processes[i].proc_mem_usage;
        if (bytes > UINT64_MAX - sum) {
            return -EOVERFLOW;
        }
        sum += bytes;
    }
    *used_bytes = sum;
    return 0;
}

static void mcs_mem_info_args_release(mcs_mem_info_args_t *args)
{
    if (atomic_fetch_sub_explicit(&args->references, 1, memory_order_acq_rel) == 1) {
        free(args);
    }
}

static void *mcs_dcmi_query_thread(void *arg)
{
    mcs_mem_info_args_t *args = (mcs_mem_info_args_t *)arg;
    args->result =
        mcs_dcmi_query_hbm_usage(args->logic_id, args->card_id, args->device_id, args->soc_version, &args->used_bytes);
    mcs_mem_info_args_release(args);
    return NULL;
}

int mcs_dcmi_soc_init(void)
{
    load_rt_libraries();

    char soc_version[MCS_SOC_VERSION_SIZE] = {0};
    int ret = RUNTIME_HOOK_CALL(rt_library_entry, rtGetSocVersion, soc_version, MCS_SOC_VERSION_SIZE);
    if (ret != 0) {
        LOG_ERROR("Failed to get SoC version, ret=%d.", ret);
        return -1;
    }
    LOG_INFO("Get socVersion: %s.", soc_version);
    g_dcmi_soc_version = strstr(soc_version, "Ascend950") != NULL ? MCS_SOC_ASCEND_950 : MCS_SOC_ASCEND_910;
    return 0;
}

static int mcs_dcmi_init_device(const enpu_dcmi_api_t *api, uint32_t phy_id, bool use_dcmi_v2, int *card_id,
                                int *device_id, int *logic_id)
{
    if (api == NULL || card_id == NULL || device_id == NULL || logic_id == NULL) {
        return -EINVAL;
    }

    int selected_card_id = -1;
    int selected_device_id = -1;
    int selected_logic_id = -1;
    int ret;
    if (use_dcmi_v2) {
        if (api->dcmiv2_init == NULL || api->dcmiv2_get_device_list == NULL) {
            return -ENOSYS;
        }
        ret = api->dcmiv2_init();
        if (ret != 0) {
            return ret;
        }

        int device_list[MCS_DCMI_MAX_DEVICES] = {0};
        int device_count = 0;
        ret = api->dcmiv2_get_device_list(device_list, &device_count, MCS_DCMI_MAX_DEVICES);
        if (ret != 0) {
            return ret;
        }
        if (device_count <= 0 || device_count > MCS_DCMI_MAX_DEVICES) {
            return -EMSGSIZE;
        }
        /* DCMI v2 IDs are container-local. Each workload container exposes one NPU, so use the first visible ID. */
        selected_logic_id = device_list[0];
        if (selected_logic_id < 0) {
            return -EINVAL;
        }
        selected_device_id = selected_logic_id;
    } else {
        if (api->dcmi_init == NULL || api->dcmi_get_card_id_device_id_from_phyid == NULL) {
            return -ENOSYS;
        }
        ret = api->dcmi_init();
        if (ret != 0) {
            return ret;
        }
        ret = api->dcmi_get_card_id_device_id_from_phyid(&selected_card_id, &selected_device_id, phy_id);
        if (ret != 0) {
            return ret;
        }
    }

    *card_id = selected_card_id;
    *device_id = selected_device_id;
    *logic_id = selected_logic_id;
    return 0;
}

int mcs_dcmi_device_init(int32_t phy_npu_id)
{
    if (phy_npu_id < 0) {
        return -1;
    }

    const char *error = NULL;
    const enpu_dcmi_api_t *api = mcs_dcmi_get_api(&error);
    if (api == NULL) {
        LOG_ERROR("Failed to load libdcmi.so: %s.", error != NULL ? error : "unknown error");
        return -1;
    }

    bool use_dcmi_v2 = g_dcmi_soc_version == MCS_SOC_ASCEND_950;
    if ((use_dcmi_v2 && api->dcmiv2_get_device_proc_mem_info == NULL) ||
        (!use_dcmi_v2 && api->dcmi_get_device_resource_info == NULL)) {
        LOG_ERROR("Required DCMI memory query symbol is unavailable.");
        return -1;
    }

    int logic_id = -1;
    int card_id = -1;
    int device_id = -1;
    int ret = mcs_dcmi_init_device(api, (uint32_t)phy_npu_id, use_dcmi_v2, &card_id, &device_id, &logic_id);
    if (ret != 0) {
        LOG_ERROR("Failed to initialize DCMI device, ret=%d, physical NPU=%d.", ret, phy_npu_id);
        return -1;
    }

    g_dcmi_logic_id = logic_id;
    g_dcmi_card_id = card_id;
    g_dcmi_device_id = device_id;
    return 0;
}

int mcs_dcmi_get_used(size_t *used)
{
    if (used == NULL) {
        return -1;
    }
    *used = 0;

    mcs_mem_info_args_t *args = calloc(1, sizeof(*args));
    if (args == NULL) {
        return -1;
    }
    args->logic_id = g_dcmi_logic_id;
    args->card_id = g_dcmi_card_id;
    args->device_id = g_dcmi_device_id;
    args->soc_version = g_dcmi_soc_version;
    args->result = -1;
    atomic_init(&args->references, 2);

    pthread_t thread;
    int ret = pthread_create(&thread, NULL, mcs_dcmi_query_thread, args);
    if (ret != 0) {
        free(args);
        return -1;
    }
    ret = pthread_join(thread, NULL);
    if (ret != 0) {
        (void)pthread_detach(thread);
        mcs_mem_info_args_release(args);
        return -1;
    }
    if (args->result != 0 || args->used_bytes > SIZE_MAX) {
        mcs_mem_info_args_release(args);
        return -1;
    }
    *used = (size_t)args->used_bytes;
    mcs_mem_info_args_release(args);
    return 0;
}
