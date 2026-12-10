/* Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * Licensed under Mulan PSL v2. */
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
#include "swap_buffer_manager_tlsf.h"
#include "swap_resolver.h"
#include "swap_resolver_thread.h"

static void test_large_tlsf_pool(void)
{
    const uint64_t pool_size = 8ULL * 1024 * 1024;
    tlsf_pool_t *pool = tlsf_create(pool_size);
    assert(pool != NULL);
    tlsf_status_t status = {0};
    assert(tlsf_get_status(pool, &status) == ENPU_SUCCESS);
    assert(status.total == pool_size);
    assert(status.free_blocks == 1);

    uint64_t offset = 0;
    assert(tlsf_malloc(pool, pool_size, "pod", 0, &offset) == ENPU_NO_RESOURCE);
    assert(tlsf_malloc(pool, 4096, "pod", 0, &offset) == ENPU_SUCCESS);
    assert(tlsf_free(pool, offset) == ENPU_SUCCESS);
    assert(tlsf_destroy(pool) == ENPU_SUCCESS);
}

static void test_swap_resolver_poll_interval(void)
{
    int resolver_token = 0;
    const uint64_t max_ms = ((useconds_t)-1) / 1000U;
    assert(swap_resolver_thread_create(&resolver_token, 0, 0) == NULL);
    assert(swap_resolver_thread_create(&resolver_token, 0, max_ms + 1) == NULL);

    swap_resolver_thread_t *thread = swap_resolver_thread_create(&resolver_token, 0, max_ms);
    assert(thread != NULL);
    assert(swap_resolver_thread_destroy(thread) == ENPU_SUCCESS);
}

int main(void)
{
    test_large_tlsf_pool();
    test_swap_resolver_poll_interval();
    /* Selection uses only the supplied candidates; no manager or device is needed. */
    npu_allocator_t allocator = {0};
    int buffer_token = 0;
    swap_resolver_t *resolver = swap_resolver_create(&allocator, (swap_buffer_manager_t *)&buffer_token, 0.8, 100);
    assert(resolver != NULL);
    swap_candidate_t candidates[] = {
        {.vnpu_id = 2, .swap_order = 2, .last_kernel_time_ns = 1},
        {.vnpu_id = 1, .swap_order = 1, .last_kernel_time_ns = 2},
        {.vnpu_id = 0, .swap_order = 0, .last_kernel_time_ns = 100},
    };
    swap_candidate_t selected = {0};
    assert(swap_resolver_select_candidate_from_list(resolver, candidates, 3, &selected) == ENPU_SUCCESS);
    assert(selected.vnpu_id == 0); /* Order precedes idle time. */
    assert(swap_resolver_select_candidate_from_list(resolver, candidates, 2, &selected) == ENPU_SUCCESS);
    assert(selected.vnpu_id == 1);
    assert(swap_resolver_select_candidate_from_list(resolver, candidates, 1, &selected) == ENPU_SUCCESS);
    assert(selected.vnpu_id == 2);
    for (int order = 0; order <= 2; ++order) {
        candidates[0].swap_order = candidates[1].swap_order = order;
        candidates[0].last_kernel_time_ns = 20;
        candidates[1].last_kernel_time_ns = 10;
        assert(swap_resolver_select_candidate_from_list(resolver, candidates, 2, &selected) == ENPU_SUCCESS);
        assert(selected.vnpu_id == 1); /* Same order: longest idle first. */
    }
    assert(swap_resolver_destroy(resolver) == ENPU_SUCCESS);
    puts("swap order selection checks passed");
    return 0;
}
