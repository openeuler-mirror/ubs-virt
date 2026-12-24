/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026-2026. All rights reserved.
 * ubs-virt-enpu is licensed under Mulan PSL v2.
 */

#include "memory_tracker.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "common.h"

static int g_pass_count = 0;
static int g_fail_count = 0;

static bool find_record_snapshot(memory_tracker_t *tracker, void *ptr, memory_record_t *snapshot)
{
    pthread_mutex_lock(&tracker->lock);
    const memory_record_t *record = memory_tracker_find(tracker, ptr);
    bool found = record != NULL;
    if (found && snapshot != NULL) {
        *snapshot = *record;
    }
    pthread_mutex_unlock(&tracker->lock);
    return found;
}

#define TEST_ASSERT(cond, msg)                                                \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "  FAIL: %s:%d - %s\n", __FILE__, __LINE__, msg); \
            g_fail_count++;                                                   \
            return;                                                           \
        }                                                                     \
        g_pass_count++;                                                       \
    } while (0)

#define TEST_ASSERT_EQ(a, b, msg) TEST_ASSERT((a) == (b), msg)
#define TEST_ASSERT_NE(a, b, msg) TEST_ASSERT((a) != (b), msg)

#define TEST_SUITE_BEGIN(name) printf("\n[%s]\n", name)
#define TEST_SUITE_END() printf("  Done\n")
#define TEST_CASE(name)        \
    printf("  - %s: ", #name); \
    test_##name();             \
    printf("OK\n")

static int g_fail_head_allocation;
static int g_head_allocations_until_failure;
static int g_destroyed_maps;

void *__real_malloc(size_t size);
HashMap *__real_hashmap_create(size_t capacity);
void __real_hashmap_destroy(HashMap *map);

void *__wrap_malloc(size_t size)
{
    if (g_head_allocations_until_failure > 0 && --g_head_allocations_until_failure == 0) {
        return NULL;
    }
    return __real_malloc(size);
}

HashMap *__wrap_hashmap_create(size_t capacity)
{
    HashMap *map = __real_hashmap_create(capacity);
    if (map != NULL) {
        g_head_allocations_until_failure = g_fail_head_allocation;
    }
    return map;
}

void __wrap_hashmap_destroy(HashMap *map)
{
    if (g_fail_head_allocation != 0 && map != NULL) {
        g_destroyed_maps++;
    }
    __real_hashmap_destroy(map);
}

static void test_create_releases_map_if_head_allocation_fails(void)
{
    for (int head = 1; head <= 2; head++) {
        g_destroyed_maps = 0;
        g_fail_head_allocation = head;
        memory_tracker_t *tracker = memory_tracker_create(16);
        g_fail_head_allocation = 0;
        g_head_allocations_until_failure = 0;

        if (tracker != NULL) {
            memory_tracker_destroy(tracker);
            TEST_ASSERT(false, "head allocation failure should abort creation");
        }
        TEST_ASSERT_EQ(g_destroyed_maps, 1, "failed creation should destroy the allocated map");
    }
}

static void test_create_destroy(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    int ret = memory_tracker_destroy(tracker);
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "destroy should succeed");

    ret = memory_tracker_destroy(NULL);
    TEST_ASSERT_EQ(ret, ENPU_FAIL, "null destroy should fail");
}

static void test_add_find_record(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    void *test_ptr = (void *)0x1000;
    uint64_t test_size = 4096;
    rtDrvMemHandle test_handle = (void *)1;

    int ret = memory_tracker_add(tracker, test_ptr, test_size, test_handle, false);
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "add should succeed");

    memory_record_t record;
    TEST_ASSERT(find_record_snapshot(tracker, test_ptr, &record), "find should succeed");
    TEST_ASSERT_EQ(record.ptr, test_ptr, "ptr should match");
    TEST_ASSERT_EQ(record.size, test_size, "size should match");
    TEST_ASSERT_EQ((intptr_t)record.handle, 1, "handle should match");
    TEST_ASSERT_EQ(record.is_swapped, false, "is_swapped should be false");
    TEST_ASSERT_EQ(record.swap_offset, 0, "swap_offset should be 0");

    memory_tracker_destroy(tracker);
}

static void test_add_multiple_records(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    void *ptrs[3] = {(void *)0x1000, (void *)0x2000, (void *)0x3000};
    rtDrvMemHandle handles[3] = {(void *)1, (void *)2, (void *)3};

    for (int i = 0; i < 3; i++) {
        int ret = memory_tracker_add(tracker, ptrs[i], 4096 * (i + 1), handles[i], false);
        TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "add should succeed");
    }

    for (int i = 0; i < 3; i++) {
        memory_record_t record;
        TEST_ASSERT(find_record_snapshot(tracker, ptrs[i], &record), "find should succeed");
        TEST_ASSERT_EQ((intptr_t)record.handle, i + 1, "handle should match");
    }

    memory_tracker_destroy(tracker);
}

static void test_destroy_with_live_map_and_handle_records(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    rtDrvMemProp_t prop = {0};
    for (uintptr_t i = 1; i <= 2; i++) {
        rtDrvMemHandle handle = (rtDrvMemHandle)i;
        int ret = memory_tracker_add_handle_record(tracker, handle, 4096, prop, 0);
        TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "add handle record should succeed");
        ret = memory_tracker_add_map_record(tracker, (void *)(i * 4096), 4096, 0, handle, 0, i, NULL);
        TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "add map record should succeed");
    }

    TEST_ASSERT_EQ(memory_tracker_destroy(tracker), ENPU_SUCCESS, "destroy should succeed with live records");
}

static void test_find_nonexistent(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    TEST_ASSERT(!find_record_snapshot(tracker, (void *)0x1000, NULL), "find nonexistent should return null");

    memory_tracker_destroy(tracker);
}

static void test_add_null_params(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    rtDrvMemHandle handle = (void *)1;

    int ret = memory_tracker_add(NULL, (void *)0x1000, 4096, handle, false);
    TEST_ASSERT_EQ(ret, ENPU_FAIL, "null tracker should fail");

    ret = memory_tracker_add(tracker, NULL, 4096, handle, false);
    TEST_ASSERT_EQ(ret, ENPU_FAIL, "null ptr should fail");

    ret = memory_tracker_add(tracker, (void *)0x1000, 0, handle, false);
    TEST_ASSERT_EQ(ret, ENPU_FAIL, "zero size should fail");

    memory_tracker_destroy(tracker);
}

static void test_remove_record(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    void *test_ptr = (void *)0x1000;
    rtDrvMemHandle handle = (void *)1;

    memory_tracker_add(tracker, test_ptr, 4096, handle, false);

    TEST_ASSERT(find_record_snapshot(tracker, test_ptr, NULL), "find should succeed before remove");

    int ret = memory_tracker_remove(tracker, test_ptr);
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "remove should succeed");

    TEST_ASSERT(!find_record_snapshot(tracker, test_ptr, NULL), "find should return null after remove");

    memory_tracker_destroy(tracker);
}

static void test_take_record_by_ptr(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    memory_tracker_add(tracker, (void *)0x1000, 4096, (void *)1, false);
    memory_tracker_add(tracker, (void *)0x2000, 4096, (void *)2, false);

    memory_record_t snapshot;
    bool found = false;
    int ret = memory_tracker_take(tracker, (void *)0x1000, &snapshot, &found);
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "take should succeed");
    TEST_ASSERT_EQ(found, true, "take should find the record");
    TEST_ASSERT_EQ(snapshot.ptr, (void *)0x1000, "snapshot ptr should match");
    TEST_ASSERT(!find_record_snapshot(tracker, (void *)0x1000, NULL), "first record should be removed");
    TEST_ASSERT(find_record_snapshot(tracker, (void *)0x2000, NULL), "second record should remain");

    ret = memory_tracker_take(tracker, (void *)0x3000, &snapshot, &found);
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "take nonexistent should succeed");
    TEST_ASSERT_EQ(found, false, "take nonexistent should report not found");

    memory_tracker_destroy(tracker);
}

/* 部分换入成功但尚未加回 hbm_used 的记录: 摘除时须核销 pending_restore_bytes */
static void test_take_cancels_pending_restore(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    void *test_ptr = (void *)0x1000;
    memory_tracker_add(tracker, test_ptr, 4096, (void *)1, false);
    pthread_mutex_lock(&tracker->lock);
    memory_record_t *record = memory_tracker_find(tracker, test_ptr);
    bool record_found = record != NULL;
    if (record_found) {
        record->restore_pending = true;
        tracker->pending_restore_bytes = 4096;
    }
    pthread_mutex_unlock(&tracker->lock);
    TEST_ASSERT(record_found, "find should succeed");

    memory_record_t snapshot;
    bool found = false;
    int ret = memory_tracker_take(tracker, test_ptr, &snapshot, &found);
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "take should succeed");
    TEST_ASSERT_EQ(found, true, "take should find the record");
    TEST_ASSERT_EQ(snapshot.restore_pending, true, "snapshot should carry pending flag");
    TEST_ASSERT_EQ(tracker->pending_restore_bytes, 0, "pending bytes should be cancelled");

    memory_tracker_destroy(tracker);
}

/* 僵尸记录由 swap_hook 在 add 之前用 take 摘除, tracker 本身不再隐式删除 */
static void test_take_drops_stale_before_add(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    void *reused_ptr = (void *)0x1000;
    memory_tracker_add(tracker, reused_ptr, 4096, (void *)reused_ptr, true);
    memory_record_t old_record;
    bool found = false;
    int ret = memory_tracker_take(tracker, reused_ptr, &old_record, &found);
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "take stale record should succeed");
    TEST_ASSERT_EQ(found, true, "old record should be found");

    /* 驱动释放后复用同一 handle: 先摘除僵尸记录, 再写入新记录, 两者不能并存 */
    ret = memory_tracker_add(tracker, reused_ptr, 8192, (void *)reused_ptr, true);
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "add reused ptr should succeed");

    memory_record_t record;
    TEST_ASSERT(find_record_snapshot(tracker, reused_ptr, &record), "find should return the new record");
    TEST_ASSERT_EQ(record.size, 8192, "size should come from the new record");
    TEST_ASSERT_NE(record.gen, old_record.gen, "gen should be refreshed");

    memory_record_t **records = NULL;
    int count = 0;
    ret = memory_tracker_collect_records(tracker, &records, &count);
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "collect should succeed");
    TEST_ASSERT_EQ(count, 1, "stale record should be dropped");
    free(records);

    memory_tracker_destroy(tracker);
}

static void test_remove_nonexistent(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    int ret = memory_tracker_remove(tracker, (void *)0x1000);
    // Source returns ENPU_SUCCESS when record not found (idempotent remove)
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "remove nonexistent is idempotent (returns success)");

    ret = memory_tracker_remove(NULL, (void *)0x1000);
    TEST_ASSERT_EQ(ret, ENPU_FAIL, "remove with null tracker should fail");

    memory_tracker_destroy(tracker);
}

static void test_mark_swapped(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    void *test_ptr = (void *)0x1000;
    rtDrvMemHandle handle = (void *)1;

    memory_tracker_add(tracker, test_ptr, 4096, handle, false);

    memory_record_t record;
    TEST_ASSERT(find_record_snapshot(tracker, test_ptr, &record), "find should succeed");
    TEST_ASSERT_EQ(record.is_swapped, false, "is_swapped should be false initially");

    int ret = memory_tracker_mark_swapped(tracker, test_ptr, 102400);
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "mark_swapped should succeed");

    TEST_ASSERT(find_record_snapshot(tracker, test_ptr, &record), "find should succeed after mark_swapped");
    TEST_ASSERT_EQ(record.is_swapped, true, "is_swapped should be true");
    TEST_ASSERT_EQ(record.swap_offset, 102400, "swap_offset should match");

    memory_tracker_destroy(tracker);
}

static void test_mark_swapped_nonexistent(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    int ret = memory_tracker_mark_swapped(tracker, (void *)0x1000, 102400);
    TEST_ASSERT_EQ(ret, ENPU_FAIL, "mark_swapped nonexistent should fail");

    memory_tracker_destroy(tracker);
}

static void test_mark_active(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    void *test_ptr = (void *)0x1000;
    rtDrvMemHandle handle1 = (void *)1;

    memory_tracker_add(tracker, test_ptr, 4096, handle1, false);
    memory_tracker_mark_swapped(tracker, test_ptr, 102400);

    memory_record_t record;
    TEST_ASSERT(find_record_snapshot(tracker, test_ptr, &record), "find should succeed");
    TEST_ASSERT_EQ(record.is_swapped, true, "is_swapped should be true before mark_active");

    rtDrvMemHandle handle2 = (void *)2;
    int ret = memory_tracker_mark_active(tracker, test_ptr, handle2);
    TEST_ASSERT_EQ(ret, ENPU_SUCCESS, "mark_active should succeed");

    TEST_ASSERT(find_record_snapshot(tracker, test_ptr, &record), "find should succeed after mark_active");
    TEST_ASSERT_EQ(record.is_swapped, false, "is_swapped should be false after mark_active");
    TEST_ASSERT_EQ((intptr_t)record.handle, 2, "handle should be updated");
    TEST_ASSERT_EQ(record.swap_offset, 0, "swap_offset should be cleared");

    memory_tracker_destroy(tracker);
}

static void test_mark_active_nonexistent(void)
{
    memory_tracker_t *tracker = memory_tracker_create(16);
    TEST_ASSERT_NE(tracker, NULL, "create should succeed");

    rtDrvMemHandle handle = (void *)1;
    int ret = memory_tracker_mark_active(tracker, (void *)0x1000, handle);
    TEST_ASSERT_EQ(ret, ENPU_FAIL, "mark_active nonexistent should fail");

    memory_tracker_destroy(tracker);
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    printf("====================================\n");
    printf("MemoryTracker Unit Tests\n");
    printf("====================================\n");

    TEST_SUITE_BEGIN("create_destroy");
    TEST_CASE(create_destroy);
    TEST_CASE(create_releases_map_if_head_allocation_fails);
    TEST_SUITE_END();

    TEST_SUITE_BEGIN("add_find");
    TEST_CASE(add_find_record);
    TEST_CASE(add_multiple_records);
    TEST_CASE(destroy_with_live_map_and_handle_records);
    TEST_CASE(find_nonexistent);
    TEST_CASE(take_drops_stale_before_add);
    TEST_SUITE_END();

    TEST_SUITE_BEGIN("invalid_params");
    TEST_CASE(add_null_params);
    TEST_SUITE_END();

    TEST_SUITE_BEGIN("remove");
    TEST_CASE(remove_record);
    TEST_CASE(take_record_by_ptr);
    TEST_CASE(take_cancels_pending_restore);
    TEST_CASE(remove_nonexistent);
    TEST_SUITE_END();

    TEST_SUITE_BEGIN("mark_swapped");
    TEST_CASE(mark_swapped);
    TEST_CASE(mark_swapped_nonexistent);
    TEST_SUITE_END();

    TEST_SUITE_BEGIN("mark_active");
    TEST_CASE(mark_active);
    TEST_CASE(mark_active_nonexistent);
    TEST_SUITE_END();

    printf("\n====================================\n");
    printf("Total: Passed %d, Failed %d\n", g_pass_count, g_fail_count);
    printf("====================================\n");

    return (g_fail_count > 0) ? 1 : 0;
}