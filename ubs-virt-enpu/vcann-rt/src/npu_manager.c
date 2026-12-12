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

#include "npu_manager.h"
#include <runtime/rt.h>
#include <stdlib.h>
#include <unistd.h>
#include "acl/acl.h"
#include "common.h"
#include "config.h"
#include "core_limiter.h"
#include "dcmi_wrapper.h"
#include "hbm_sampler.h"
#include "include/common.h"
#include "mem_limiter.h"
#include "runtime_hook.h"
#include "shm_manager.h"
#include "swap_hook.h"
#include "swap_monitor_thread.h"
#include "utils.h"
#include "vnpu_stats.h"

pthread_once_t once_init = PTHREAD_ONCE_INIT;
pthread_once_t post_init_flag = PTHREAD_ONCE_INIT;
/* registry_slot/vcann_rt_id 以 -1 表示"未注册": 若默认值为 0, 注册失败(降级)的进程
 * 会把自身显存计入 slot 0 并误用别人的 swap buffer, 因此这里显式初始化为 -1 */
static struct npu_info g_npu_info = {.registry_slot = -1, .vcann_rt_id = -1};

#define SOC_VERSION_SIZE 50

bool is_core_limit(void)
{
    return g_npu_info.is_core_limit;
}

size_t get_mem_request_quota(void)
{
    return g_npu_info.mem_request_quota;
}

size_t get_mem_limit_quota(void)
{
    return g_npu_info.mem_limit_quota;
}

// 当request=limit, 不使能显存超分, 不进行换入换出
bool get_swap_enabled(void)
{
    return g_npu_info.mem_request_quota != g_npu_info.mem_limit_quota;
}

void set_mem_request_quota(size_t mem)
{
    g_npu_info.mem_request_quota = mem;
}

void set_mem_limit_quota(size_t mem)
{
    g_npu_info.mem_limit_quota = mem;
}

uint8_t get_core_limit_quota(void)
{
    return g_npu_info.core_limit_quota;
}

uint32_t get_aicore_num(void)
{
    return g_npu_info.aicore_num;
}

int get_device_id(void)
{
    return g_npu_info.device_id;
}

int get_logic_id(void)
{
    return g_npu_info.logic_id;
}

uint8_t get_soc_version(void)
{
    return g_npu_info.soc_version;
}

uint8_t get_vnpu_id(void)
{
    return g_npu_info.vnpu_id;
}

uint8_t get_vnpu_priority(void)
{
    return g_npu_info.vnpu_priority;
}

char *get_vnpu_shm_id(void)
{
    return g_npu_info.shm_id;
}

int get_card_id(void)
{
    return g_npu_info.card_id;
}

schedule_policy_t get_sched_policy(void)
{
    return g_npu_info.sched_policy;
}

bool check_init_success(void)
{
    return g_npu_info.initialization;
}

int get_mem_used(size_t *used)
{
    if (used == NULL) {
        LOG_ERROR("Failed to get memory usage, input argument used can not be NULL");
        return ENPU_FAIL;
    }

    npu_info *npu = &g_npu_info;
    int rc = enpu_dcmi_get_device_resource_info(npu->logic_id, npu->card_id, npu->device_id, used);
    CHECK_RETURN_ERROR_CODE(rc, "Failed to get device resource info.");
    return ENPU_SUCCESS;
}

uint64_t get_vnpu_swapped_size(void)
{
    shm_state_t *state = get_shm_state();
    if (state == NULL) {
        return 0;
    }
    vnpu_shm_entry_t *entry = shm_get_entry(state, get_vnpu_id());
    if (entry == NULL) {
        return 0;
    }

    /* 汇总本 vNPU 当前已换出到主机内存的字节数. 仅统计 swapped==true 的活跃槽位:
     * swap_size 在换入完成后仍保留(作为 swap buffer 已分配标记), 不能计入 */
    uint64_t total = 0;
    for (int i = 0; i < MAX_PROCESSES_PER_VNPU; i++) {
        process_entry_t *pe = &entry->processes[i];
        if (!atomic_load(&pe->active) || !atomic_load(&pe->swapped)) {
            continue;
        }
        total += atomic_load(&pe->swap_size);
    }
    return total;
}

int enpu_config_info_init()
{
    CHECK_RETURN_RANGE_INT(config.phy_npu_id, 0, MAX_NPU_ID);
    CHECK_RETURN_RANGE_INT(config.vnpu_id, 0, (MAX_VNPU - 1));

    size_t max_memory_quota = SIZE_MAX / MB_TO_B;
    if (config.memory_request == 0 && config.memory_limit == 0) {
        CHECK_RETURN_RANGE_INT((size_t)config.memory_quota, 1, max_memory_quota);
        g_npu_info.mem_request_quota = (size_t)config.memory_quota * MB_TO_B;
        g_npu_info.mem_limit_quota = (size_t)config.memory_quota * MB_TO_B;
    } else {
        CHECK_RETURN_RANGE_INT((size_t)config.memory_request, 1, max_memory_quota);
        CHECK_RETURN_RANGE_INT((size_t)config.memory_limit, 1, max_memory_quota);
        if (config.memory_request > config.memory_limit) {
            LOG_ERROR("memory-request must be <= memory-limit: request=%llu, limit=%llu",
                      (unsigned long long)config.memory_request, (unsigned long long)config.memory_limit);
            return ENPU_FAIL;
        }
        g_npu_info.mem_request_quota = config.memory_request * MB_TO_B;
        g_npu_info.mem_limit_quota = config.memory_limit * MB_TO_B;
    }

    if (config.scheduling_policy == SCHED_POLICY_FIXED_SHARE || config.scheduling_policy == SCHED_POLICY_ELASTIC) {
        CHECK_RETURN_RANGE_INT(config.aicore_quota, 1, MAX_CORE_QUOTA);

        g_npu_info.core_limit_quota = (uint8_t)config.aicore_quota;
        g_npu_info.is_core_limit = true;
    } else if (config.scheduling_policy == SCHED_POLICY_BEST_EFFORT) {
        g_npu_info.is_core_limit = false;
    } else {
        LOG_ERROR("scheduling policy is illegal, %s = %d, should in range [0, %d]\n", OPTION_SCHEDULING_POLICY,
                  config.scheduling_policy, SCHED_POLICY_BEST_EFFORT);
        return ENPU_FAIL;
    }

    g_npu_info.pnpu_id = config.phy_npu_id;
    g_npu_info.vnpu_id = config.vnpu_id;
    g_npu_info.vnpu_priority = (uint8_t)config.vnpu_priority;
    g_npu_info.sched_policy = config.scheduling_policy;

    int ret = strcpy_s(g_npu_info.shm_id, sizeof(g_npu_info.shm_id), config.shm_id);
    CHECK_COND_RETURN_ERROR_CODE(ret != 0, "Failed to copy the shm_id from the config to the npu manager.");

    LOG_INFO("Successfully to initialize vnpu device.");
    return ENPU_SUCCESS;
}

int enpu_load_config(void)
{
    int rc = load_config(NPU_CONFIG_PATH);
    CHECK_RETURN_ERROR_CODE(rc, "Failed to initialize npu manager.");
    return enpu_config_info_init();
}

int enpu_soc_init(void)
{
    char socVersion[SOC_VERSION_SIZE] = {0};
    aclError res = RUNTIME_HOOK_CALL(rt_library_entry, rtGetSocVersion, socVersion, SOC_VERSION_SIZE);
    CHECK_COND_RETURN_ERROR_CODE(res != ACL_RT_SUCCESS, "Call rtGetSocVersion fails.");
    LOG_INFO("Get socVersion: %s.", socVersion);

    if (strstr(socVersion, "Ascend950") != NULL) {
        g_npu_info.soc_version = SOC_VERSION_ASCEND_950;
    } else if (strstr(socVersion, "Ascend310") != NULL) {
        g_npu_info.soc_version = SOC_VERSION_ASCEND_310;
    } else {
        g_npu_info.soc_version = SOC_VERSION_ASCEND_910;
    }

    int ret = register_callback(g_npu_info.soc_version);
    CHECK_RETURN_ERROR_CODE(ret, "Failed to register callback.");

    return ENPU_SUCCESS;
}

int enpu_device_init(void)
{
    int card_id = -1;
    int device_id = -1;
    int logic_id = -1;

    int rc = enpu_dcmi_get_card_info(g_npu_info.pnpu_id, &card_id, &device_id, &logic_id, g_npu_info.soc_version);
    CHECK_RETURN_ERROR_CODE(rc, "Failed to get card info by enpu_device_init, err:%d npu:%d", rc, g_npu_info.pnpu_id);

    g_npu_info.card_id = card_id;
    g_npu_info.device_id = device_id;
    g_npu_info.logic_id = logic_id;

    unsigned int aicore_num = 0;
    rc = enpu_dcmi_get_aicore_num(logic_id, card_id, device_id, &aicore_num);
    if (rc == ENPU_SUCCESS && aicore_num > 0) {
        g_npu_info.aicore_num = aicore_num;
    } else {
        g_npu_info.aicore_num = DEFAULT_AICORE_NUM;
        LOG_WARN("Failed to get aicore num (ret=%d), fallback to default %u.", rc, (unsigned)DEFAULT_AICORE_NUM);
    }
    LOG_INFO("Device aicore num = %u.", g_npu_info.aicore_num);
    return ENPU_SUCCESS;
}

static shm_state_t *g_shm_state = NULL;
atomic_bool g_shm_state_init = false;

shm_state_t *get_shm_state(void)
{
    if (!atomic_load(&g_shm_state_init) && g_npu_info.shm_id[0] != '\0') {
        g_shm_state = shm_state_posix_shm_attach(g_npu_info.pnpu_id, g_npu_info.shm_id);
        atomic_store(&g_shm_state_init, true);
    }
    return g_shm_state;
}

int32_t get_registry_slot(void)
{
    return g_npu_info.registry_slot;
}

uint64_t get_last_seen_cmd_seq(void)
{
    return g_npu_info.last_seen_cmd_seq;
}

void set_last_seen_cmd_seq(uint64_t seq)
{
    g_npu_info.last_seen_cmd_seq = seq;
}

int register_to_shm_state(shm_state_t *state, int vnpu_id)
{
    if (state == NULL || vnpu_id < 0 || vnpu_id >= MAX_VNPU_PER_DIE) {
        LOG_ERROR("register_to_shm_state: invalid params");
        return ENPU_FAIL;
    }

    int32_t vcann_rt_id = atomic_fetch_add(&state->next_vcann_rt_id, 1);
    if (vcann_rt_id <= 0) {
        vcann_rt_id = 1;
        atomic_store(&state->next_vcann_rt_id, 2);
    }

    vnpu_shm_entry_t *vnpu_entry = &state->entries[vnpu_id];

    int slot = -1;
    for (int i = 0; i < MAX_PROCESSES_PER_VNPU; i++) {
        bool expected = false;
        if (atomic_compare_exchange_strong(&vnpu_entry->processes[i].active, &expected, true)) {
            slot = i;
            break;
        }
    }

    if (slot < 0) {
        LOG_ERROR("register_to_shm_state: no free slot for vnpu_id=%d", vnpu_id);
        return ENPU_FAIL;
    }

    process_entry_t *entry = &vnpu_entry->processes[slot];
    entry->vcann_rt_id = vcann_rt_id;
    entry->pid = (int32_t)getpid();
    atomic_store(&entry->swapped, false);
    atomic_store(&entry->last_heartbeat_ns, ns_now());
    atomic_store(&entry->hbm_used, 0);
    entry->swap_offset = 0;
    atomic_store(&entry->swap_size, 0);
    atomic_store(&entry->ack_pending_seq, 0); /* 新注册进程不参与注册前已下发的换出命令 */

    g_npu_info.vcann_rt_id = vcann_rt_id;
    g_npu_info.registry_slot = slot;
    g_npu_info.last_seen_cmd_seq = atomic_load(&state->swap_cmd.cmd_seq);

    LOG_INFO("register_to_shm_state: vcann_rt_id=%d, pid=%d, vnpu_id=%d, slot=%d", vcann_rt_id, entry->pid, vnpu_id,
             slot);
    return ENPU_SUCCESS;
}

void unregister_from_shm_state(shm_state_t *state, int vnpu_id, int slot)
{
    if (state == NULL || vnpu_id < 0 || vnpu_id >= MAX_VNPU_PER_DIE || slot < 0 || slot >= MAX_PROCESSES_PER_VNPU) {
        return;
    }

    vnpu_shm_entry_t *vnpu_entry = &state->entries[vnpu_id];
    process_entry_t *entry = &vnpu_entry->processes[slot];

    /* 原子取走进程余额，避免与 watchdog 重复扣减。 */
    uint_fast64_t remaining = atomic_exchange(&entry->hbm_used, 0);
    if (remaining > 0) {
        uint_fast64_t used = atomic_load(&vnpu_entry->hbm_used);
        uint_fast64_t next;
        do {
            next = used >= remaining ? used - remaining : 0;
        } while (!atomic_compare_exchange_weak(&vnpu_entry->hbm_used, &used, next));
    }

    atomic_store(&entry->swapped, false);
    atomic_store(&entry->active, false);

    LOG_INFO("unregister_from_shm_state: vcann_rt_id=%d, vnpu_id=%d, slot=%d, released_hbm=%llu", entry->vcann_rt_id,
             vnpu_id, slot, (unsigned long long)remaining);

    g_npu_info.registry_slot = -1;
    g_npu_info.vcann_rt_id = -1;
}

static void __enpu_global_init(void)
{
    int rc = enpu_load_config();
    CHECK_COND_RETURN(rc != ENPU_SUCCESS, "Failed to load npu config.");

    rc = enpu_soc_init();
    CHECK_COND_RETURN(rc != ENPU_SUCCESS, "Failed to initialize enpu soc.");

    rc = enpu_device_init();
    CHECK_COND_RETURN(rc != ENPU_SUCCESS, "Failed to initialize enpu device.");

    shm_state_t *state = get_shm_state();
    if (state != NULL && get_swap_enabled()) {
        rc = register_to_shm_state(state, g_npu_info.vnpu_id);
        if (rc != ENPU_SUCCESS) {
            /* 注册失败（如槽位耗尽）不阻断原有软切分流程，仅降级为本进程不参与换入换出 */
            LOG_WARN("Failed to register to shm_state (ret=%d), swap disabled for this process.", rc);
        }

        if (rc == ENPU_SUCCESS) {
            rc = swap_hook_global_init(g_npu_info.vnpu_id);
        }
        if (rc != ENPU_SUCCESS) {
            /* swap 是附加能力: 初始化失败(如 swap buffer 尚未就绪)不阻断原有软切分流程,
             * 仅告警并降级为本进程不参与换入换出 */
            LOG_WARN("Failed to initialize swap hook (ret=%d), swap disabled for this session.", rc);

            /* 初始化失败的进程不会创建 monitor 线程, 留在注册表中会永久占用
             * swap_cmd.refcount 的递减份额, 导致换出完成判定卡死; 这里注销该进程 */
            int slot = get_registry_slot();
            if (slot >= 0) {
                unregister_from_shm_state(state, g_npu_info.vnpu_id, slot);
            }
        }
    } else if (state != NULL) {
        LOG_INFO("HBM request equals limit; swap is disabled and swap hook initialization is skipped.");
    }

    rc = memory_limiter_init();
    CHECK_COND_RETURN(rc != ENPU_SUCCESS, "Failed to initialize memory limiter");

    rc = vnpu_stats_init(get_vnpu_shm_id());
    CHECK_ERROR_CODE(rc, "Failed to initialize vnpu stats, utilization statistics will be unavailable");

    rc = aicore_limiter_initialize();
    CHECK_COND_RETURN(rc != ENPU_SUCCESS, "Failed to initialize aicore limiter");

    rc = setenv("ENPU_ENABLE", "True", 1);
    CHECK_COND_RETURN(rc != ENPU_SUCCESS, "Failed to set environment variable");

    g_npu_info.initialization = true;
    /* Independent of core-limit policy and duration sampling. Do not make a
     * telemetry failure block allocation/runtime initialization. */
    if (rc == ENPU_SUCCESS && hbm_sampler_start() != ENPU_SUCCESS) {
        LOG_WARN("[HBM-STATS] Periodic container HBM collection unavailable for this process.");
    }
    LOG_INFO("[VNPU-STATS] Workload initialized: phy=%u logic=%d card=%d device=%d vnpu=%u shm=%s "
             "policy=%d core_limit=%d duration_sampling=%d core_quota=%d. "
             "Statistics remain enabled independently of core limiting.",
             g_npu_info.pnpu_id, get_logic_id(), get_card_id(), get_device_id(), get_vnpu_id(), get_vnpu_shm_id(),
             get_sched_policy(), is_core_limit(), get_vnpu_stats_enable(), get_core_limit_quota());
    LOG_INFO("[VNPU-STATS] Workload configuration source: %s.", NPU_CONFIG_PATH);
    LOG_INFO("Successfully to initialize all module.");
}

void enpu_global_init(void)
{
    pthread_once(&once_init, __enpu_global_init);
}

int update_shm_hbm_request(size_t request_quota)
{
    shm_state_t *state = get_shm_state();
    if (state == NULL) {
        return ENPU_FAIL;
    }
    return shm_update_hbm_request(state, g_npu_info.vnpu_id, (uint64_t)request_quota);
}

void __enpu_global_init_post(void)
{
    size_t freeSize = 0;
    size_t totalSize = 0;
    size_t requestSize = get_mem_request_quota();
    size_t limitSize = get_mem_limit_quota();
    aclError ret = RUNTIME_HOOK_CALL(rt_library_entry, rtMemGetInfoEx, RT_MEMORYINFO_HBM, &freeSize, &totalSize);
    LOG_DEBUG("Call rtMemGetInfoEx return:%d, free HBM size:%zu, total HBM size:%zu, request:%zu, limit:%zu.", ret,
              freeSize, totalSize, requestSize, limitSize);
    if (ret != RT_ERROR_NONE) {
        LOG_ERROR("Get available HBM size failed: ret:%d.", ret);
    } else if (requestSize > totalSize || limitSize > totalSize) {
        if (get_shm_state() != NULL) {
            LOG_WARN("Configured HBM request: %zu or limit: %zu exceeds total HBM: %zu; shared quotas are unchanged.",
                     requestSize, limitSize, totalSize);
        } else if (limitSize > totalSize) {
            LOG_WARN("Configured HBM limit:%zu exceeds total HBM:%zu; capping local HBM limit.", limitSize, totalSize);
            set_mem_limit_quota(totalSize);
        } else {
            LOG_WARN("Configured HBM request:%zu exceeds total HBM:%zu.", requestSize, totalSize);
        }
    }

    swap_monitor_thread_t **monitor_thread = swap_monitor_get_thread();
    if (*monitor_thread != NULL) {
        int ret = swap_monitor_thread_start(*monitor_thread);
        if (ret != ENPU_SUCCESS && swap_monitor_thread_destroy(*monitor_thread) == ENPU_SUCCESS) {
            *monitor_thread = NULL;
        }
    } else {
        LOG_INFO("swap monitor thread is not created, skip starting thread.");
    }
}

void enpu_global_init_post(void)
{
    pthread_once(&post_init_flag, __enpu_global_init_post);
}

size_t get_hbm_request_free(void)
{
    shm_state_t *state = get_shm_state();
    if (state == NULL) {
        return 0;
    }
    return (size_t)shm_get_hbm_request_free(state);
}

size_t get_mem_dynamic_free(void)
{
    shm_state_t *state = get_shm_state();
    if (state == NULL) {
        return 0;
    }
    size_t dynamic_free = shm_get_dynamic_free(state);
    return dynamic_free;
}

int update_shm_used(size_t used)
{
    shm_state_t *state = get_shm_state();
    if (state == NULL) {
        return ENPU_FAIL;
    }
    return shm_update_used(state, g_npu_info.vnpu_id, (uint64_t)used);
}

/* 换出重试上限: 防止换出执行端异常时永久自旋, 超限后按内存不足失败返回 */
#define SWAP_OUT_MAX_RETRY 10
/* manager 故障期间换出请求无人消费, 限时等待后按失败返回, 请求标志保留在 shm
 * 不回滚: manager 恢复后 resolver 仍会异步消费该请求并最终完成腾挪. */
#define SWAP_OUT_WAIT_TIMEOUT_NS (30ULL * 1000000000ULL)
#define SWAP_OUT_WAIT_INTERVAL_NS (10ULL * 1000000ULL)

static bool wait_swap_out_completed(atomic_bool *completed)
{
    uint64_t deadline = ns_now() + SWAP_OUT_WAIT_TIMEOUT_NS;
    while (!atomic_load(completed)) {
        uint64_t now = ns_now();
        if (now >= deadline) {
            return false;
        }
        uint64_t remain = deadline - now;
        ns_sleep(remain < SWAP_OUT_WAIT_INTERVAL_NS ? remain : SWAP_OUT_WAIT_INTERVAL_NS);
    }
    return true;
}

int check_and_swap_out(size_t requested, uint8_t flag)
{
    for (int retry = 0; retry < SWAP_OUT_MAX_RETRY; retry++) {
        /* 腾挪判断使用物理口径(不扣 swapped): 本 vNPU 换出/换入自身数据时 used+swapped
         * 保持不变, 若复用 rtMemGetInfoEx 扣减 swapped 后的 freeSize, 全量换出后
         * freeSize 恒为 0, 任何换出动作都无法使其回升, 换入路径将永久失败.
         * 分配限流(memory_check/rtMemGetInfoEx)仍保持扣减 swapped 的逻辑口径, 此处
         * 仅评估物理可用空间, 公式形状与 rtMemGetInfoEx 同构 */
        size_t quota = get_mem_limit_quota();
        size_t used;
        int ret = get_mem_used(&used);
        CHECK_COND_RETURN_ERROR_CODE((ret != ENPU_SUCCESS), "Get mem used failed! ret:%d.", ret);

        size_t dynamic_free = get_mem_dynamic_free();
        size_t request = get_mem_request_quota();
        size_t remain = (used >= quota) ? 0 : quota - used;
        size_t freeSize;
        if (request > used) {
            size_t headroom = request - used;
            size_t free_mem_1 = (headroom > SIZE_MAX - dynamic_free) ? SIZE_MAX : headroom + dynamic_free;
            freeSize = (free_mem_1 < remain) ? free_mem_1 : remain;
        } else {
            freeSize = (dynamic_free < remain) ? dynamic_free : remain;
        }
        LOG_DEBUG("Physical free HBM for swap: %zu, requested:%zu, used:%zu, dynamic_free:%zu.", freeSize, requested,
                  used, dynamic_free);

        if (requested <= freeSize) {
            return ENPU_SUCCESS;
        }

        shm_state_t *state = get_shm_state();
        if (state == NULL) {
            LOG_ERROR("check_and_swap_out: shm state unavailable, requested=%zu.", requested);
            return ENPU_FAIL;
        }
        if (!wait_swap_out_completed(&state->swap_out_cmd.completed)) {
            LOG_WARN("check_and_swap_out: previous swap-out request not completed in 30s, action=%d, completed=%d, "
                     "requested=%zu.",
                     atomic_load(&state->swap_out_cmd.action), (int)atomic_load(&state->swap_out_cmd.completed),
                     requested);
            return ENPU_FAIL;
        }

        /* 多进程并置请求：取"并集"。已有更高优先级请求则不覆盖（仅设置请求标志，
         * 由 enpu-manager 写 swap_cmd 触发所有相关进程各自换出） */
        int existing = atomic_load(&state->swap_out_cmd.action);
        if (existing == SWAP_OUT_NONE || (flag == SWAP_OUT_FROM_ALL && existing == SWAP_OUT_FROM_BORROWED)) {
            atomic_store(&state->swap_out_cmd.target_vnpu_id, get_vnpu_id());
            atomic_store(&state->swap_out_cmd.action, flag);
            atomic_store(&state->swap_out_cmd.completed, false);
        }

        if (!wait_swap_out_completed(&state->swap_out_cmd.completed)) {
            LOG_WARN("check_and_swap_out: swap-out request not consumed in 30s, action=%d, completed=%d, "
                     "requested=%zu, keep request for later recovery.",
                     atomic_load(&state->swap_out_cmd.action), (int)atomic_load(&state->swap_out_cmd.completed),
                     requested);
            return ENPU_FAIL;
        }
    }

    LOG_ERROR("check_and_swap_out: free HBM still insufficient after %d retries, requested=%zu.", SWAP_OUT_MAX_RETRY,
              requested);
    return ENPU_FAIL;
}
