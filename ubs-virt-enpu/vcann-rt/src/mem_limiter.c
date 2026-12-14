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

#include "mem_limiter.h"
#include <acl/acl.h>
#include <errno.h>
#include <runtime/rt.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "runtime_hook.h"
#include "shm_manager.h"

bool memory_check(size_t requested)
{
    size_t used = 0;
    int ret = get_mem_used(&used);
    CHECK_COND_RETURN_(ret != 0, false, "get mem used failed.");
    /* 已换出到主机内存的部分仍占用本 vNPU 的 limit 口径, 否则换出释放 HBM 后
     * 可绕过 limit 超额申请新显存 */
    size_t swapped = (size_t)get_vnpu_swapped_size();
    used = (used > SIZE_MAX - swapped) ? SIZE_MAX : used + swapped;
    size_t quota = get_mem_limit_quota();
    size_t total;
    bool result = __builtin_add_overflow(requested, used, &total);
    CHECK_COND_RETURN_(result, false, "User requested mem size too big! Request:%zu B, used:%zu B, quota:%zu B.",
                       requested, used, quota);
    CHECK_COND_RETURN_((total > quota), false, "Out of memory! Request:%zu B, used:%zu B, quota:%zu B.", requested,
                       used, quota);
    return true;
}

bool memory_check_elastic(size_t requested)
{
    size_t used = 0;
    int ret = get_mem_used(&used);
    CHECK_COND_RETURN_(ret != 0, false, "get mem used failed.");
    /* 已换出到主机内存的部分仍占用本 vNPU 的 limit 口径, 否则换出释放 HBM 后
     * 可绕过 limit 超额申请新显存 */
    size_t swapped = (size_t)get_vnpu_swapped_size();
    used = (used > SIZE_MAX - swapped) ? SIZE_MAX : used + swapped;

    size_t new_total;
    bool overflow = __builtin_add_overflow(requested, used, &new_total);
    CHECK_COND_RETURN_(overflow, false, "User requested mem size too big! Request:%zu B, used:%zu B.", requested, used);

    size_t limit = get_mem_limit_quota();
    CHECK_COND_RETURN_((new_total > limit), false,
                       "Out of memory (over limit)! Request:%zu B, used:%zu B, limit quato:%zu B.", requested, used,
                       limit);

    size_t request_quota = get_mem_request_quota();
    if (request_quota == 0 || new_total <= request_quota) {
        LOG_DEBUG("Memory check elastic: within request quota. new_total=%zu, request=%zu", new_total, request_quota);
        ret = check_and_swap_out(requested, SWAP_OUT_FROM_BORROWED);
        CHECK_COND_RETURN_((ret != ENPU_SUCCESS), false, "Check and swap out failed, request=%zu.", requested);
        return true;
    }

    size_t dynamic_free = get_mem_dynamic_free();
    size_t borrow_needed = (used > request_quota) ? requested : new_total - request_quota;
    CHECK_COND_RETURN_((borrow_needed > dynamic_free), false,
                       "Out of memory (dynamic free insufficient)! borrow_needed=%zu B, dynamic_free=%zu B.",
                       borrow_needed, dynamic_free);

    LOG_DEBUG("Memory check elastic: borrow allowed. borrow_needed=%zu, dynamic_free=%zu", borrow_needed, dynamic_free);
    return true;
}

int guard_memory(size_t requested, bool swap_enabled)
{
    file_lock lock = file_lock_create(lock_path(), LOCK_EX);
    if (!file_lock_isvalid(&lock) || !lock.held) {
        LOG_ERROR("Guard memory failed to create file lock!");
        file_lock_destroy(&lock);
        return ACL_ERROR_FAILURE;
    }

    bool check_result;
    if (swap_enabled && get_swap_enabled()) {
        check_result = memory_check_elastic(requested);
    } else {
        check_result = memory_check(requested);
    }

    if (!check_result) {
        LOG_ERROR("Guard memory out of memory error for requested:%zd", requested);
        file_lock_destroy(&lock);
        return ACL_ERROR_STORAGE_OVER_LIMIT;
    }
    file_lock_destroy(&lock);
    return ENPU_SUCCESS;
}

const char *lock_path()
{
    return MEMCTL_LOCK_PATH;
}

/* 锁目录权限 0750：owner rwx / group r-x / other ---. group 不可写, 否则同组进程
 * 能 unlink 掉 memctl.lock 另建一个, 破坏 guard_memory 的跨进程互斥.  */
#define FILE_LOCK_DIR_MODE (S_IRWXU | S_IRGRP | S_IXGRP)

static int check_lock_directory(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0) {
        return ENPU_FAIL;
    }
    if (!S_ISDIR(st.st_mode)) {
        errno = ENOTDIR;
        return ENPU_FAIL;
    }
    if ((st.st_uid != 0 && st.st_uid != geteuid()) || (st.st_mode & (S_IWGRP | S_IWOTH)) != 0) {
        errno = EACCES;
        return ENPU_FAIL;
    }
    return ENPU_SUCCESS;
}

static int mkdir_lock_directory(const char *path, mode_t mode)
{
    if (mkdir(path, mode) == 0) {
        return ENPU_SUCCESS;
    }
    return errno == EEXIST ? check_lock_directory(path) : ENPU_FAIL;
}

static int mkdir_recursive(const char *path, mode_t mode)
{
    char tmp[FILE_PATH_LEN];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) {
        return ENPU_FAIL;
    }
    if (strcpy_s(tmp, sizeof(tmp), path) != 0) {
        return ENPU_FAIL;
    }
    if (tmp[len - 1] == '/') {
        tmp[len - 1] = '\0';
    }

    if (tmp[0] == '/' && check_lock_directory("/") != ENPU_SUCCESS) {
        return ENPU_FAIL;
    }
    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir_lock_directory(tmp, mode) != ENPU_SUCCESS) {
                return ENPU_FAIL;
            }
            *p = '/';
        }
    }
    return mkdir_lock_directory(tmp, mode);
}

int create_file_lock_base_dir()
{
    const char *path = lock_path();
    if (path == NULL) {
        LOG_ERROR("lock_path() returned NULL.");
        return ENPU_FAIL;
    }

    char dir[FILE_PATH_LEN];
    if (strcpy_s(dir, sizeof(dir), path) != 0) {
        LOG_ERROR("Failed to copy lock path.");
        return ENPU_FAIL;
    }

    char *last_slash = strrchr(dir, '/');
    if (last_slash == NULL) {
        LOG_ERROR("Invalid lock path (no directory component): %s.", path);
        return ENPU_FAIL;
    }
    *last_slash = '\0';

    if (strlen(dir) == 0) {
        LOG_ERROR("Empty directory path derived from %s.", path);
        return ENPU_FAIL;
    }

    int ret = mkdir_recursive(dir, FILE_LOCK_DIR_MODE);
    if (ret != ENPU_SUCCESS) {
        char errbuf[128] = {0};
        (void)strerror_r(errno, errbuf, sizeof(errbuf));
        LOG_ERROR("create %s failed, err is %s.", dir, errbuf);
        return ENPU_FAIL;
    }

    LOG_INFO("create %s success", dir);
    return ENPU_SUCCESS;
}

int memory_limiter_init()
{
    return create_file_lock_base_dir();
}
