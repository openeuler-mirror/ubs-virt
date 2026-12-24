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
 *
 * Memory allocation hooks enforce the aggregate vNPU quota with DCMI usage
 * queries before forwarding to the real runtime. No local allocation counter
 * or pointer registry is maintained.
 */

#include "ascend_compat.h"
#include "mem_limiter.h"
#include "runtime_hook.h"

#include <dlfcn.h>
#include <stdatomic.h>

#define COMMON_ENPU_SUCCESS 0

static atomic_int g_mem_hooks_active = 0;

void activate_mem_hooks(void)
{
    atomic_store_explicit(&g_mem_hooks_active, 1, memory_order_release);
}

static int mem_hooks_active(void)
{
    return atomic_load_explicit(&g_mem_hooks_active, memory_order_acquire);
}

RUNTIME_HOOK_DEFINE(rtMalloc, void **devPtr, uint64_t size, rtMemType_t type, const uint16_t moduleId)
{
    typedef rtError_t (*real_fn_t)(void **, uint64_t, rtMemType_t, uint16_t);
    static real_fn_t real = NULL;
    if (real == NULL) {
        real = (real_fn_t)dlsym(RTLD_NEXT, "rtMalloc");
    }
    if (!mem_hooks_active()) {
        return real ? real(devPtr, size, type, moduleId) : -1;
    }
    int ret = guard_memory(size);
    if (ret != COMMON_ENPU_SUCCESS) {
        return ret;
    }
    return real ? real(devPtr, size, type, moduleId) : -1;
}

RUNTIME_HOOK_DEFINE(rtMallocCached, void **devPtr, uint64_t size, rtMemType_t type, const uint16_t moduleId)
{
    typedef rtError_t (*real_fn_t)(void **, uint64_t, rtMemType_t, uint16_t);
    static real_fn_t real = NULL;
    if (real == NULL) {
        real = (real_fn_t)dlsym(RTLD_NEXT, "rtMallocCached");
    }
    if (!mem_hooks_active()) {
        return real ? real(devPtr, size, type, moduleId) : -1;
    }
    int ret = guard_memory(size);
    if (ret != COMMON_ENPU_SUCCESS) {
        return ret;
    }
    return real ? real(devPtr, size, type, moduleId) : -1;
}

RUNTIME_HOOK_DEFINE(rtDvppMalloc, void **devPtr, uint64_t size, uint16_t moduleId)
{
    typedef rtError_t (*real_fn_t)(void **, uint64_t, uint16_t);
    static real_fn_t real = NULL;
    if (real == NULL) {
        real = (real_fn_t)dlsym(RTLD_NEXT, "rtDvppMalloc");
    }
    if (!mem_hooks_active()) {
        return real ? real(devPtr, size, moduleId) : -1;
    }
    int ret = guard_memory(size);
    if (ret != COMMON_ENPU_SUCCESS) {
        return ret;
    }
    return real ? real(devPtr, size, moduleId) : -1;
}

RUNTIME_HOOK_DEFINE(rtDvppMallocWithFlag, void **devPtr, uint64_t size, uint32_t flag, const uint16_t moduleId)
{
    typedef rtError_t (*real_fn_t)(void **, uint64_t, uint32_t, uint16_t);
    static real_fn_t real = NULL;
    if (real == NULL) {
        real = (real_fn_t)dlsym(RTLD_NEXT, "rtDvppMallocWithFlag");
    }
    if (!mem_hooks_active()) {
        return real ? real(devPtr, size, flag, moduleId) : -1;
    }
    int ret = guard_memory(size);
    if (ret != COMMON_ENPU_SUCCESS) {
        return ret;
    }
    return real ? real(devPtr, size, flag, moduleId) : -1;
}

RUNTIME_HOOK_DEFINE(rtMemAlloc, void **devPtr, uint64_t size, rtMallocPolicy policy, rtMallocAdvise advise,
                    rtMallocConfig_t *cfg)
{
    typedef rtError_t (*real_fn_t)(void **, uint64_t, rtMallocPolicy, rtMallocAdvise, rtMallocConfig_t *);
    static real_fn_t real = NULL;
    if (real == NULL) {
        real = (real_fn_t)dlsym(RTLD_NEXT, "rtMemAlloc");
    }
    if (!mem_hooks_active()) {
        return real ? real(devPtr, size, policy, advise, cfg) : -1;
    }
    int ret = guard_memory(size);
    if (ret != COMMON_ENPU_SUCCESS) {
        return ret;
    }
    return real ? real(devPtr, size, policy, advise, cfg) : -1;
}

RUNTIME_HOOK_DEFINE(rtMemAllocManaged, void **ptr, uint64_t size, uint32_t flag, const uint16_t moduleId)
{
    typedef rtError_t (*real_fn_t)(void **, uint64_t, uint32_t, uint16_t);
    static real_fn_t real = NULL;
    if (real == NULL) {
        real = (real_fn_t)dlsym(RTLD_NEXT, "rtMemAllocManaged");
    }
    if (!mem_hooks_active()) {
        return real ? real(ptr, size, flag, moduleId) : -1;
    }
    int ret = guard_memory(size);
    if (ret != COMMON_ENPU_SUCCESS) {
        return ret;
    }
    return real ? real(ptr, size, flag, moduleId) : -1;
}

RUNTIME_HOOK_DEFINE(rtMallocPhysical, rtDrvMemHandle *handle, size_t size, rtDrvMemProp_t *prop, uint64_t flags)
{
    typedef rtError_t (*real_fn_t)(rtDrvMemHandle *, size_t, rtDrvMemProp_t *, uint64_t);
    static real_fn_t real = NULL;
    if (real == NULL) {
        real = (real_fn_t)dlsym(RTLD_NEXT, "rtMallocPhysical");
    }
    if (!mem_hooks_active()) {
        return real ? real(handle, size, prop, flags) : -1;
    }
    int ret = guard_memory(size);
    if (ret != COMMON_ENPU_SUCCESS) {
        return ret;
    }
    return real ? real(handle, size, prop, flags) : -1;
}

RUNTIME_HOOK_DEFINE(rtFree, void *devPtr)
{
    typedef rtError_t (*real_fn_t)(void *);
    static real_fn_t real = NULL;
    if (real == NULL) {
        real = (real_fn_t)dlsym(RTLD_NEXT, "rtFree");
    }
    return real ? real(devPtr) : -1;
}

RUNTIME_HOOK_DEFINE(rtDvppFree, void *devPtr)
{
    typedef rtError_t (*real_fn_t)(void *);
    static real_fn_t real = NULL;
    if (real == NULL) {
        real = (real_fn_t)dlsym(RTLD_NEXT, "rtDvppFree");
    }
    return real ? real(devPtr) : -1;
}

RUNTIME_HOOK_DEFINE(rtMemFree, void *devPtr)
{
    typedef rtError_t (*real_fn_t)(void *);
    static real_fn_t real = NULL;
    if (real == NULL) {
        real = (real_fn_t)dlsym(RTLD_NEXT, "rtMemFree");
    }
    return real ? real(devPtr) : -1;
}

RUNTIME_HOOK_DEFINE(rtMemGetInfoEx, rtMemInfoType_t memInfoType, size_t *freeSize, size_t *totalSize)
{
    if (!mem_hooks_active()) {
        typedef rtError_t (*real_fn_t)(rtMemInfoType_t, size_t *, size_t *);
        static real_fn_t real = NULL;
        if (real == NULL) {
            real = (real_fn_t)dlsym(RTLD_NEXT, "rtMemGetInfoEx");
        }
        return real ? real(memInfoType, freeSize, totalSize) : -1;
    }
    if (freeSize == NULL || totalSize == NULL) {
        return -1;
    }
    size_t quota = get_mem_limit_quota();
    size_t used;
    int ret = get_mem_used(&used);
    if (ret != COMMON_ENPU_SUCCESS) {
        return -1;
    }
    *freeSize = (used >= quota) ? 0 : (quota - used);
    *totalSize = quota;
    return COMMON_ENPU_SUCCESS;
}
