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

#include "shm_manager.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "log.h"
#include "securec.h"

#define MAX_RETRY_COUNT 50
#define RETRY_INTERVAL_MS 100000

shm_state_t *g_shm_state;

shm_state_t *shm_state_posix_shm_attach(int phy_id, const char *die_id)
{
    if (die_id == NULL || strlen(die_id) == 0) {
        LOG_ERROR("die_id is NULL or empty");
        return NULL;
    }

    if (phy_id < 0) {
        LOG_ERROR("Invalid phy_id: %d", phy_id);
        return NULL;
    }

    char shm_name[128];
    int ret = snprintf_s(shm_name, sizeof(shm_name), sizeof(shm_name) - 1, "/shm_state-%d-%s", phy_id, die_id);
    if (ret < 0) {
        LOG_ERROR("Failed to construct POSIX shm name for phy_id=%d, die_id=%s", phy_id, die_id);
        return NULL;
    }

    shm_state_t *state = NULL;
    int fd = -1;

    for (int retry = 0; retry < MAX_RETRY_COUNT; retry++) {
        fd = shm_open(shm_name, O_RDWR, 0644);
        if (fd < 0) {
            if (retry < MAX_RETRY_COUNT - 1) {
                LOG_DEBUG("POSIX shm %s not found, retry %d/%d", shm_name, retry + 1, MAX_RETRY_COUNT);
                usleep(RETRY_INTERVAL_MS);
                continue;
            }
            LOG_DEBUG("POSIX shm %s not available after %d retries", shm_name, MAX_RETRY_COUNT);
            return NULL;
        }

        void *addr = mmap(NULL, sizeof(shm_state_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (addr == MAP_FAILED) {
            LOG_ERROR("Failed to mmap POSIX shm %s, error: %s", shm_name, strerror(errno));
            close(fd);
            return NULL;
        }

        state = (shm_state_t *)addr;

        if (!atomic_load(&state->initialized)) {
            munmap(state, sizeof(shm_state_t));
            close(fd);
            state = NULL;
            fd = -1;

            if (retry < MAX_RETRY_COUNT - 1) {
                LOG_DEBUG("shm_state not initialized, retry %d/%d", retry + 1, MAX_RETRY_COUNT);
                usleep(RETRY_INTERVAL_MS);
                continue;
            }
            LOG_ERROR("shm_state not initialized after %d retries", MAX_RETRY_COUNT);
            return NULL;
        }

        if (state->version != SHM_STATE_VERSION) {
            LOG_ERROR("shm_state version mismatch: expected %d, got %d", SHM_STATE_VERSION, state->version);
            munmap(state, sizeof(shm_state_t));
            close(fd);
            return NULL;
        }

        break;
    }

    close(fd);

    LOG_INFO("Successfully attached shm_state: phy_id=%d, shm_id=%s, version=%d, hbm_total=%lu", state->phy_id,
             state->shm_id, state->version, state->hbm_total);

    return state;
}

void shm_state_posix_shm_detach(shm_state_t *state)
{
    if (state == NULL) {
        return;
    }

    munmap(state, sizeof(shm_state_t));
    LOG_INFO("Detached shm_state mapping");
}

vnpu_shm_entry_t *shm_get_entry(shm_state_t *state, int32_t vnpu_id)
{
    if (state == NULL) {
        LOG_ERROR("shm_state is NULL");
        return NULL;
    }

    if (vnpu_id < 0 || vnpu_id >= MAX_VNPU_PER_DIE) {
        LOG_ERROR("Invalid vnpu_id: %d", vnpu_id);
        return NULL;
    }

    if (!vnpu_bitmap_test(state->vnpu_bitmap, vnpu_id)) {
        LOG_WARN("vnpu_id %d not allocated in shm_state", vnpu_id);
        return NULL;
    }

    return &state->entries[vnpu_id];
}

int shm_update_hbm_request(shm_state_t *state, int32_t vnpu_id, uint64_t request_quota)
{
    if (state == NULL) {
        LOG_ERROR("shm_state is NULL");
        return ENPU_FAIL;
    }

    vnpu_shm_entry_t *entry = shm_get_entry(state, vnpu_id);
    if (entry == NULL) {
        LOG_ERROR("Failed to get entry for vnpu_id: %d", vnpu_id);
        return ENPU_FAIL;
    }

    if (request_quota > UINT64_MAX / MB_TO_B) {
        LOG_ERROR("HBM request for vnpu_id %d cannot be represented in bytes: %lu MiB", vnpu_id, request_quota);
        return ENPU_FAIL;
    }

    atomic_store(&entry->hbm_request, request_quota);
    LOG_DEBUG("Updated hbm_request for vnpu_id %d to %lu", vnpu_id, request_quota);

    return ENPU_SUCCESS;
}

int shm_update_used(shm_state_t *state, int32_t vnpu_id, uint64_t used)
{
    if (state == NULL) {
        LOG_ERROR("shm_state is NULL");
        return ENPU_FAIL;
    }

    vnpu_shm_entry_t *entry = shm_get_entry(state, vnpu_id);
    if (entry == NULL) {
        LOG_ERROR("Failed to get entry for vnpu_id: %d", vnpu_id);
        return ENPU_FAIL;
    }

    atomic_store(&entry->hbm_used, used);
    LOG_DEBUG("Updated hbm_used for vnpu_id %d to %lu", vnpu_id, used);

    return ENPU_SUCCESS;
}

static uint64_t shm_get_hbm_free(shm_state_t *state, bool include_borrowed)
{
    if (state == NULL) {
        LOG_ERROR("shm_state is NULL");
        return 0;
    }

    uint64_t remaining = state->hbm_total;
    for (int vnpu_id = 0; vnpu_id < MAX_VNPU_PER_DIE; vnpu_id++) {
        if (!vnpu_bitmap_test(state->vnpu_bitmap, vnpu_id)) {
            continue;
        }

        uint64_t request_mib = atomic_load(&state->entries[vnpu_id].hbm_request);
        /* Check the byte budget before converting MiB so even invalid shared values cannot wrap. */
        if (request_mib > remaining / MB_TO_B) {
            return 0;
        }
        uint64_t charged = request_mib * MB_TO_B;
        if (include_borrowed) {
            uint64_t used = atomic_load(&state->entries[vnpu_id].hbm_used);
            if (used > charged) {
                charged = used;
            }
        }
        if (charged > remaining) {
            return 0;
        }
        remaining -= charged;
    }
    return remaining;
}

uint64_t shm_get_dynamic_free(shm_state_t *state)
{
    uint64_t remaining = shm_get_hbm_free(state, true);
    LOG_DEBUG("Dynamic free: %lu bytes", remaining);
    return remaining;
}

uint64_t shm_get_hbm_request_free(shm_state_t *state)
{
    uint64_t remaining = shm_get_hbm_free(state, false);
    LOG_DEBUG("HBM request free: %lu bytes", remaining);
    return remaining;
}

int shm_check_swap_cmd(shm_state_t *state, int32_t *vnpu_id, int32_t *action)
{
    if (state == NULL || vnpu_id == NULL || action == NULL) {
        LOG_ERROR("Invalid parameters");
        return -1;
    }

    *vnpu_id = state->swap_cmd.target_vnpu_id;
    *action = atomic_load(&state->swap_cmd.action);

    return 0;
}

void shm_ack_swap_cmd(shm_state_t *state)
{
    if (state == NULL) {
        LOG_ERROR("shm_state is NULL");
        return;
    }

    atomic_store(&state->swap_cmd.completed, true);
    atomic_store(&state->swap_cmd.action, SWAP_ACTION_NONE);
    if (state->swap_cmd.target_vnpu_id == state->swap_out_cmd.target_vnpu_id) {
        atomic_store(&state->swap_out_cmd.completed, true);
    }
}

bool shm_swap_ack_done(shm_state_t *state, int32_t vnpu_id, uint64_t seq)
{
    if (state == NULL || vnpu_id < 0 || vnpu_id >= MAX_VNPU_PER_DIE) {
        LOG_ERROR("shm_swap_ack_done: invalid params, vnpu_id=%d", vnpu_id);
        return false;
    }

    if (seq == 0) {
        return true; /* 没有 epoch, 不存在待办 */
    }

    vnpu_shm_entry_t *entry = &state->entries[vnpu_id];
    for (int i = 0; i < MAX_PROCESSES_PER_VNPU; i++) {
        if (atomic_load(&entry->processes[i].ack_pending_seq) == seq) {
            return false; /* 仍有槽位欠本 epoch 一次 ack */
        }
    }
    return true;
}

/* 收尾: 仅当共享内存里的当前 epoch 仍是 seq 时置 completed, 避免把 acks 打到一个
 * manager 刚刚下发的新命令上. 先看 action 是因为 watchdog 完成时会同时把 action 清成 NONE. */
static void swap_cmd_finish_if_epoch(shm_state_t *state, int32_t vnpu_id, uint64_t seq)
{
    if (atomic_load(&state->swap_cmd.cmd_seq) != seq) {
        return;
    }
    if (atomic_load(&state->swap_cmd.action) != SWAP_ACTION_OUT) {
        return; /* 已被其他 ack 者/watchdog 收尾 */
    }
    if (!shm_swap_ack_done(state, vnpu_id, seq)) {
        return;
    }
    if (atomic_load(&state->swap_cmd.cmd_seq) != seq) {
        return;
    }
    shm_ack_swap_cmd(state);
}

int shm_try_ack_swap_cmd(shm_state_t *state, int32_t vnpu_id, int slot, uint64_t seq)
{
    bool bad_vnpu = (vnpu_id < 0) || (vnpu_id >= MAX_VNPU_PER_DIE);
    bool bad_slot = (slot < 0) || (slot >= MAX_PROCESSES_PER_VNPU);
    if (state == NULL || bad_vnpu || bad_slot || (seq == 0)) {
        LOG_ERROR("shm_try_ack_swap_cmd: invalid params, vnpu_id=%d, slot=%d, seq=%lu", vnpu_id, slot,
                  (unsigned long)seq);
        return -1;
    }

    process_entry_t *entry = &state->entries[vnpu_id].processes[slot];
    /* 抢占式清 marker: 进程自己 ack 与 watchdog 代 ack 之间只有一方能成功, 保证恰好一次 */
    if (atomic_exchange(&entry->ack_pending_seq, 0) != seq) {
        return -1;
    }

    int prev = atomic_fetch_sub(&state->swap_cmd.refcount, 1);
    int remain = (prev > 0) ? prev - 1 : 0;

    swap_cmd_finish_if_epoch(state, vnpu_id, seq);
    return remain;
}

void shm_set_process_swapped(shm_state_t *state, int32_t vnpu_id, int slot, bool swapped)
{
    if (state == NULL) {
        LOG_ERROR("shm_state is NULL");
        return;
    }
    if (vnpu_id < 0 || vnpu_id >= MAX_VNPU_PER_DIE || slot < 0 || slot >= MAX_PROCESSES_PER_VNPU) {
        LOG_ERROR("Invalid vnpu_id=%d or slot=%d", vnpu_id, slot);
        return;
    }

    atomic_store(&state->entries[vnpu_id].processes[slot].swapped, swapped);
    LOG_DEBUG("Set process[%d].swapped=%d for vnpu_id=%d", slot, swapped, vnpu_id);
}

bool shm_get_process_swapped(shm_state_t *state, int32_t vnpu_id, int slot)
{
    if (state == NULL) {
        LOG_ERROR("shm_state is NULL");
        return false;
    }
    if (vnpu_id < 0 || vnpu_id >= MAX_VNPU_PER_DIE || slot < 0 || slot >= MAX_PROCESSES_PER_VNPU) {
        LOG_ERROR("Invalid vnpu_id=%d or slot=%d", vnpu_id, slot);
        return false;
    }

    return atomic_load(&state->entries[vnpu_id].processes[slot].swapped);
}

bool shm_get_vnpu_all_swapped(shm_state_t *state, int32_t vnpu_id)
{
    if (state == NULL) {
        LOG_ERROR("shm_state is NULL");
        return false;
    }
    if (vnpu_id < 0 || vnpu_id >= MAX_VNPU_PER_DIE) {
        LOG_ERROR("Invalid vnpu_id=%d", vnpu_id);
        return false;
    }

    vnpu_shm_entry_t *entry = &state->entries[vnpu_id];
    for (int i = 0; i < MAX_PROCESSES_PER_VNPU; i++) {
        if (atomic_load(&entry->processes[i].active) && !atomic_load(&entry->processes[i].swapped)) {
            return false;
        }
    }
    return true;
}