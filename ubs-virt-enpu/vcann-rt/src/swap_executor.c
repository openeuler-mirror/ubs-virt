/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026-2026. All rights reserved.
 * ubs-virt-enpu is licensed under Mulan PSL v2.
 */

#include "swap_executor.h"
#include <stdlib.h>
#include <string.h>
#include "common.h"
#include "npu_manager.h"

// rtMemcpyKind_t
#define RT_MEMCPY_HOST_TO_DEVICE 1
#define RT_MEMCPY_DEVICE_TO_HOST 2
#define NORMAL_PAGE_TYPE 0U
#define HBM_TYPE 0U

struct swap_executor {
    void *swap_buffer_base;
    void **base_ref;
};

swap_executor_t *swap_executor_create(void *swap_buffer_base)
{
    if (swap_buffer_base == NULL) {
        return NULL;
    }

    swap_executor_t *executor = (swap_executor_t *)calloc(1, sizeof(swap_executor_t));
    if (executor == NULL) {
        return NULL;
    }

    executor->swap_buffer_base = swap_buffer_base;
    executor->base_ref = &executor->swap_buffer_base;

    return executor;
}

int swap_executor_destroy(swap_executor_t *executor)
{
    if (executor == NULL) {
        return ENPU_FAIL;
    }

    free(executor);
    return ENPU_SUCCESS;
}

static void release_reserved_va(void *va)
{
    int ret = RUNTIME_HOOK_CALL(rt_library_entry, rtReleaseMemAddress, va);
    CHECK_COND_LOG_(ret != ACL_RT_SUCCESS, "Failed to release swap virtual address, ret=%d.", ret);
}

static void free_swap_handle(rtDrvMemHandle handle)
{
    int ret = RUNTIME_HOOK_CALL(rt_library_entry, rtFreePhysical, handle);
    CHECK_COND_LOG_(ret != ACL_RT_SUCCESS, "Failed to free swap physical memory, ret=%d.", ret);
}

static bool unmap_swap_va(void *va)
{
    int ret = RUNTIME_HOOK_CALL(rt_library_entry, rtUnmapMem, va);
    CHECK_COND_LOG_(ret != ACL_RT_SUCCESS, "Failed to unmap swap virtual address, ret=%d.", ret);
    return ret == ACL_RT_SUCCESS;
}

int swap_executor_swap_out(swap_executor_t *executor, memory_tracker_t *tracker, memory_record_t **records, int count,
                           uint64_t swap_offset, uint64_t *act_swapped)
{
    if (executor == NULL || executor->base_ref == NULL || *executor->base_ref == NULL || records == NULL ||
        count <= 0) {
        return ENPU_FAIL;
    }

    uint64_t current_offset = swap_offset;
    tracker->check_record = 0;

    for (int i = 0; i < count; i++) {
        memory_record_t *record = records[i];
        if (record == NULL || record->ptr == NULL || record->is_swapped) {
            continue;
        }

        void *dst = (void *)((uintptr_t)(*executor->base_ref) + current_offset);
        if (record->is_physical) {
            void *va;
            int rc = memory_tracker_get_map_va(tracker, record->ptr, record->gen, &va);
            bool reserved = false;
            if (rc != ENPU_SUCCESS || va == NULL) {
                rc = RUNTIME_HOOK_CALL(rt_library_entry, rtReserveMemAddress, &va, record->size, 0, NULL, 0);
                if (rc != RT_ERROR_NONE) {
                    LOG_INFO("Alloc va for physical mem failed.");
                    continue;
                }
                rc = RUNTIME_HOOK_CALL(rt_library_entry, rtMapMem, va, record->size, 0, record->handle, 0);
                if (rc != RT_ERROR_NONE) {
                    LOG_INFO("Map va and physical mem failed.");
                    release_reserved_va(va);
                    continue;
                }
                reserved = true;
            }
            rc = RUNTIME_HOOK_CALL(rt_library_entry, rtMemcpy, dst, record->size, va, record->size,
                                   RT_MEMCPY_DEVICE_TO_HOST);
            if (rc != RT_ERROR_NONE) {
                LOG_INFO("swap_executor_swap_out: rtMemcpy failed for record=%p, ret=%d, swap_offset=%lu", record, rc,
                         current_offset);
                if (reserved && unmap_swap_va(va)) {
                    release_reserved_va(va);
                }
                continue;
            }
            rc = RUNTIME_HOOK_CALL(rt_library_entry, rtUnmapMem, va);
            if (rc != RT_ERROR_NONE) {
                LOG_INFO("Unmap va and physical mem failed.");
                continue;
            }
            if (reserved) {
                rc = RUNTIME_HOOK_CALL(rt_library_entry, rtReleaseMemAddress, va);
                if (rc != RT_ERROR_NONE) {
                    LOG_INFO("Release va for physical mem failed.");
                    continue;
                }
            }
        } else {
            int ret = RUNTIME_HOOK_CALL(rt_library_entry, rtMemcpy, dst, record->size, record->ptr, record->size,
                                        RT_MEMCPY_DEVICE_TO_HOST);
            if (ret != RT_ERROR_NONE) {
                LOG_INFO("swap_executor_swap_out: rtMemcpy failed for record=%p, ret=%d, swap_offset=%lu", record, ret,
                         current_offset);
                continue;
            }
            ret = RUNTIME_HOOK_CALL(rt_library_entry, rtUnmapMem, record->ptr);
            if (ret != RT_ERROR_NONE) {
                LOG_INFO("swap_executor_swap_out: rtUnmapMem failed for record=%p, ret=%d", record, ret);
                continue;
            }
        }
        int ret = RUNTIME_HOOK_CALL(rt_library_entry, rtFreePhysical, record->handle);
        if (ret != RT_ERROR_NONE) {
            LOG_INFO("swap_executor_swap_out: rtFreePhysical failed for record=%p, ret=%d", record, ret);
            continue;
            ;
        }

        memory_record_mark_swapped(record, current_offset);
        current_offset += record->size;
        *act_swapped += record->size;
        tracker->check_record++;
    }

    if (tracker->check_record != (size_t)count) {
        LOG_WARN("swap_executor_swap_out: check_record=%zu != expected count=%d", tracker->check_record, count);
    }

    return ENPU_SUCCESS;
}

int swap_executor_swap_in(swap_executor_t *executor, void **ptr, uint64_t offset, uint64_t *size,
                          rtDrvMemHandle *new_handle, uint8_t flag)
{
    if (executor == NULL || ptr == NULL || size == NULL || new_handle == NULL) {
        return ENPU_FAIL;
    }
    bool reserved = flag == NOT_MEMCPY_FLAG;
    /* 普通内存申请不读取换出池；真正换入时须在申请设备内存前确认映射有效。 */
    if (!reserved && (executor->base_ref == NULL || *executor->base_ref == NULL)) {
        return ENPU_FAIL;
    }

    rtDrvMemProp_t rtProp = {};
    rtProp.side = ACL_MEM_LOCATION_TYPE_DEVICE;
    rtProp.devid = get_device_id();
    rtProp.module_id = APP_MODE_ID_U16;
    rtProp.pg_type = NORMAL_PAGE_TYPE;
    rtProp.mem_type = HBM_TYPE;

    size_t granularity = 0UL;
    int ret = RUNTIME_HOOK_CALL(rt_library_entry, rtMemGetAllocationGranularity, &rtProp, 0, &granularity);
    CHECK_COND_RETURN_ERROR_CODE(ret != ACL_RT_SUCCESS, "Get granularity failed.");
    // 根据查询到的内存申请粒度做内存对齐, 以便节约内存
    size_t alignedSize = ((*size + granularity - 1U) / granularity) * granularity;

    rtDrvMemHandle handle = NULL;
    ret = RUNTIME_HOOK_CALL(rt_library_entry, rtMallocPhysical, &handle, alignedSize, &rtProp, 0);
    CHECK_COND_RETURN_ERROR_CODE(ret != ACL_RT_SUCCESS, "Malloc physical failed.");

    void *va = NULL;
    if (reserved) {
        ret = RUNTIME_HOOK_CALL(rt_library_entry, rtReserveMemAddress, &va, alignedSize, 0, NULL, 0);
        if (ret != ACL_RT_SUCCESS) {
            LOG_ERROR("Malloc va failed, ret=%d.", ret);
            free_swap_handle(handle);
            return ret;
        }
    } else {
        va = *ptr;
    }

    ret = RUNTIME_HOOK_CALL(rt_library_entry, rtMapMem, va, alignedSize, 0, handle, 0);
    if (ret != ACL_RT_SUCCESS) {
        LOG_ERROR("Map mem failed, ret=%d.", ret);
        free_swap_handle(handle);
        if (reserved) {
            release_reserved_va(va);
        }
        return ENPU_FAIL;
    }

    if (!reserved) {
        void *src = (void *)((uintptr_t)(*executor->base_ref) + offset);
        ret =
            RUNTIME_HOOK_CALL(rt_library_entry, rtMemcpy, va, alignedSize, src, alignedSize, RT_MEMCPY_HOST_TO_DEVICE);
        if (ret != ACL_RT_SUCCESS) {
            LOG_ERROR("Swap in memcpy failed, ret=%d.", ret);
            if (unmap_swap_va(va)) {
                free_swap_handle(handle);
            }
            return ENPU_FAIL;
        }
    }

    *ptr = va;
    *size = alignedSize;
    *new_handle = handle;
    return ENPU_SUCCESS;
}

int swap_executor_swap_in_physical(swap_executor_t *executor, memory_tracker_t *tracker, rtDrvMemHandle handle,
                                   uint64_t gen, uint64_t offset, uint64_t *size, rtDrvMemHandle *new_handle)
{
    if (executor == NULL || executor->base_ref == NULL || *executor->base_ref == NULL || handle == NULL ||
        size == NULL || new_handle == NULL) {
        return ENPU_FAIL;
    }

    rtDrvMemProp_t rtProp = {};
    uint64_t flags = 0;
    uint64_t alloc_size = *size;
    int ret = memory_tracker_get_handle_prop(tracker, handle, &alloc_size, &rtProp, &flags);
    if (ret != ENPU_SUCCESS) {
        LOG_INFO("Get handle prop failed.");
        rtProp.side = ACL_MEM_LOCATION_TYPE_DEVICE;
        rtProp.devid = get_device_id();
        rtProp.module_id = APP_MODE_ID_U16;
        rtProp.pg_type = NORMAL_PAGE_TYPE;
        rtProp.mem_type = HBM_TYPE;
    }
    rtDrvMemHandle allocated_handle = NULL;
    ret = RUNTIME_HOOK_CALL(rt_library_entry, rtMallocPhysical, &allocated_handle, alloc_size, &rtProp, flags);
    CHECK_COND_RETURN_ERROR_CODE(ret != ACL_RT_SUCCESS, "Malloc physical failed.");

    void *va = NULL;
    ret = memory_tracker_get_map_va(tracker, handle, gen, &va);
    bool reserved = ret != ENPU_SUCCESS || va == NULL;
    if (reserved) {
        ret = RUNTIME_HOOK_CALL(rt_library_entry, rtReserveMemAddress, &va, alloc_size, 0, NULL, 0);
        if (ret != ACL_RT_SUCCESS) {
            LOG_ERROR("Alloc va failed, ret=%d.", ret);
            free_swap_handle(allocated_handle);
            return ENPU_FAIL;
        }
        ret = RUNTIME_HOOK_CALL(rt_library_entry, rtMapMem, va, alloc_size, 0, allocated_handle, 0);
    } else {
        size_t map_size = 0;
        size_t map_offset = 0;
        uint64_t map_flags = 0;
        ret = memory_tracker_get_map_prop(tracker, va, &map_size, &map_offset, &map_flags);
        if (ret == ENPU_SUCCESS) {
            ret = RUNTIME_HOOK_CALL(rt_library_entry, rtMapMem, va, map_size, map_offset, allocated_handle, map_flags);
        } else {
            ret = RUNTIME_HOOK_CALL(rt_library_entry, rtMapMem, va, alloc_size, 0, allocated_handle, 0);
        }
    }
    if (ret != ACL_RT_SUCCESS) {
        LOG_ERROR("Map mem failed, ret=%d.", ret);
        free_swap_handle(allocated_handle);
        if (reserved) {
            release_reserved_va(va);
        }
        return ENPU_FAIL;
    }

    void *src = (void *)((uintptr_t)(*executor->base_ref) + offset);
    ret = RUNTIME_HOOK_CALL(rt_library_entry, rtMemcpy, va, alloc_size, src, alloc_size, RT_MEMCPY_HOST_TO_DEVICE);
    if (ret != ACL_RT_SUCCESS) {
        LOG_ERROR("Swap in memcpy failed, ret=%d.", ret);
        if (unmap_swap_va(va)) {
            free_swap_handle(allocated_handle);
            if (reserved) {
                release_reserved_va(va);
            }
        }
        return ENPU_FAIL;
    }

    if (reserved) {
        if (!unmap_swap_va(va)) {
            return ENPU_FAIL;
        }
        ret = RUNTIME_HOOK_CALL(rt_library_entry, rtReleaseMemAddress, va);
        if (ret != ACL_RT_SUCCESS) {
            LOG_ERROR("Release va failed, ret=%d.", ret);
            free_swap_handle(allocated_handle);
            return ENPU_FAIL;
        }
    }

    *size = alloc_size;
    *new_handle = allocated_handle;
    return ENPU_SUCCESS;
}
swap_executor_t *swap_executor_create_ref(void **base_ref)
{
    if (base_ref == NULL) {
        return NULL;
    }

    swap_executor_t *executor = (swap_executor_t *)calloc(1, sizeof(swap_executor_t));
    if (executor == NULL) {
        return NULL;
    }

    executor->base_ref = base_ref;

    return executor;
}
