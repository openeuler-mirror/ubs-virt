/* Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * Licensed under Mulan PSL v2. */
#define _GNU_SOURCE
#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "pod_watchdog.h"
#include "shm_manager.h"

static int mutex_init_calls;
static int fail_mutex_init_at;

int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr)
{
    if (fail_mutex_init_at != 0 && ++mutex_init_calls == fail_mutex_init_at) {
        return EAGAIN;
    }
    int (*real_mutex_init)(pthread_mutex_t *, const pthread_mutexattr_t *) = dlsym(RTLD_NEXT, "pthread_mutex_init");
    assert(real_mutex_init != NULL);
    return real_mutex_init(mutex, attr);
}

static void test_sched_init_failure(int fail_at)
{
    char name[64];
    assert(snprintf(name, sizeof(name), "/enpu-sched-test-%ld-%d", (long)getpid(), fail_at) > 0);
    vnpu_time_slice_sched_t *sched = NULL;
    mutex_init_calls = 0;
    fail_mutex_init_at = fail_at;
    assert(shm_struct_init(name, &sched) == ENPU_FAIL);
    assert(mutex_init_calls == fail_at);
    assert(sched == NULL);
    fail_mutex_init_at = 0;

    int fd = shm_open(name, O_RDONLY, 0);
    assert(fd >= 0);
    vnpu_time_slice_sched_t *view = mmap(NULL, sizeof(*view), PROT_READ, MAP_SHARED, fd, 0);
    assert(close(fd) == 0);
    assert(view != MAP_FAILED);
    assert(atomic_load(&view->magic_number) == VNPU_SCHED_MAGIC_UNINITIALIZED);
    assert(munmap(view, sizeof(*view)) == 0);

    assert(shm_struct_init(name, &sched) == ENPU_SUCCESS);
    assert(atomic_load(&sched->magic_number) == VNPU_SCHED_MAGIC_INITIALIZED);
    assert(pthread_mutex_lock(&sched->vnpu_schedule_mutex[0]) == 0);
    assert(pthread_mutex_unlock(&sched->vnpu_schedule_mutex[0]) == 0);
    assert(shm_struct_cleanup(name, sched, 0) == ENPU_SUCCESS);
}

static void test_watchdog_reclaims_unfinished_swap(void)
{
    const uint64_t pool_size = 1024 * 1024;
    const uint64_t block_size = 4096;
    shm_state_t *state = calloc(1, sizeof(*state));
    vnpu_time_slice_sched_t *sched = calloc(1, sizeof(*sched));
    shm_manager_t *mgr = shm_manager_create();
    assert(state != NULL && sched != NULL && mgr != NULL);
    pod_watchdog_t *watchdog = pod_watchdog_create(mgr, NULL, NULL);
    assert(watchdog != NULL);

    assert(snprintf(state->swap_pool_name, sizeof(state->swap_pool_name), "/enpu-pool-test-%ld", (long)getpid()) > 0);
    int fd = shm_open(state->swap_pool_name, O_CREAT | O_EXCL | O_RDWR, 0600);
    assert(fd >= 0);
    assert(ftruncate(fd, pool_size) == 0);
    assert(close(fd) == 0);
    assert(pthread_mutex_init(&state->swap_in_mutex, NULL) == 0);
    assert(shm_swap_buffer_pool_init(state, 0, pool_size) == ENPU_SUCCESS);

    mgr->shm_states[0] = state;
    mgr->sched_structs[0] = sched;
    vnpu_bitmap_set(state->vnpu_bitmap, 0);
    vnpu_shm_entry_t *entry = &state->entries[0];
    atomic_store(&entry->processes[0].active, true);
    atomic_store(&entry->processes[1].active, true);
    atomic_store(&entry->processes[1].swapped, true);
    assert(shm_alloc_per_process(state, 0, 0, block_size) == ENPU_SUCCESS);
    assert(shm_alloc_per_process(state, 0, 1, block_size) == ENPU_SUCCESS);
    swap_buffer_status_t status;
    assert(shm_swap_buffer_pool_get_status(0, &status) == ENPU_SUCCESS);
    assert(status.used > 0);

    struct timespec ts;
    assert(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
    uint64_t now = (uint64_t)ts.tv_sec * 1000000000ULL + ts.tv_nsec;
    assert(now > POD_ALIVE_TIMEOUT_NS + 1);
    atomic_store(&sched->last_alive_time_ns[0], now - POD_ALIVE_TIMEOUT_NS - 1);
    assert(pod_watchdog_poll_and_cleanup(watchdog) == ENPU_SUCCESS);

    assert(shm_swap_buffer_pool_get_status(0, &status) == ENPU_SUCCESS);
    assert(status.used == 0);
    for (int slot = 0; slot < 2; slot++) {
        assert(!atomic_load(&entry->processes[slot].active));
        assert(atomic_load(&entry->processes[slot].swap_size) == 0);
    }

    assert(pod_watchdog_destroy(watchdog) == ENPU_SUCCESS);
    mgr->shm_states[0] = NULL;
    mgr->sched_structs[0] = NULL;
    assert(shm_manager_destroy(mgr) == ENPU_SUCCESS);
    assert(shm_swap_buffer_pool_deinit(state, 0, false) == ENPU_SUCCESS);
    assert(pthread_mutex_destroy(&state->swap_in_mutex) == 0);
    free(sched);
    free(state);
}

int main(void)
{
    test_sched_init_failure(2);
    test_sched_init_failure(VNPU_SCHED_MAX_VNPU + 1);
    test_watchdog_reclaims_unfinished_swap();
    puts("shared scheduling initialization and watchdog recovery checks passed");
    return 0;
}
