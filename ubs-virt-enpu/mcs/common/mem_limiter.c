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

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ascend_compat.h"
#include "mcs_log.h"
#include "securec.h"

#ifdef MCS_TEST
#define MCS_MEMCTL_LOCK_PATH "/tmp/mcs-test-memctl/memctl.lock"
#else
#define MCS_MEMCTL_LOCK_PATH "/run/enpu/mcs/memctl.lock"
#endif

#define MCS_DIR_MODE (S_IRWXU | S_IRGRP | S_IXGRP)
#define MCS_LOCK_FILE_MODE (S_IRUSR | S_IWUSR)

#define COMMON_CHECK_COND_RETURN(cond, rt, fmt, ...)             \
    do {                                                         \
        if (cond) {                                              \
            fprintf(stderr, "COMMON: " fmt "\n", ##__VA_ARGS__); \
            return rt;                                           \
        }                                                        \
    } while (0)

typedef struct {
    int fd;
    bool held;
} mcs_file_lock_t;

static const char *mcs_mem_lock_path(void)
{
    return MCS_MEMCTL_LOCK_PATH;
}

static bool mcs_file_lock_release(mcs_file_lock_t *lock)
{
    if (lock == NULL) {
        LOG_ERROR("file_lock_release: lock is NULL");
        return false;
    }
    if (!lock->held) {
        LOG_ERROR("file_lock_release: lock not held");
        return false;
    }

    if (flock(lock->fd, LOCK_UN) != 0) {
        char errbuf[128] = {0};
        const char *error = strerror_r(errno, errbuf, sizeof(errbuf));
        LOG_ERROR("unlock failed, fd %d, errno %s.", lock->fd, error != NULL ? error : "unknown error");
        return false;
    }
    lock->held = false;
    return true;
}

static void mcs_file_lock_destroy(mcs_file_lock_t *lock)
{
    if (lock == NULL || lock->fd < 0) {
        return;
    }
    if (lock->held) {
        (void)mcs_file_lock_release(lock);
    }
    if (close(lock->fd) == -1) {
        char errbuf[128] = {0};
        const char *error = strerror_r(errno, errbuf, sizeof(errbuf));
        LOG_ERROR("close file failed, fd %d, errno is %s", lock->fd, error != NULL ? error : "unknown error");
    }
    lock->fd = -1;
    lock->held = false;
}

static mcs_file_lock_t mcs_file_lock_create(void)
{
    mcs_file_lock_t lock = {.fd = -1, .held = false};
    lock.fd = open(mcs_mem_lock_path(), O_CREAT | O_RDONLY | O_CLOEXEC | O_NOFOLLOW, MCS_LOCK_FILE_MODE);
    if (lock.fd < 0) {
        return lock;
    }
    if (flock(lock.fd, LOCK_EX) != 0) {
        mcs_file_lock_destroy(&lock);
        return lock;
    }
    lock.held = true;
    return lock;
}

static int mcs_mkdir_recursive(const char *path, mode_t mode)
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
    for (char *p = tmp + 1; *p != '\0'; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
                return ENPU_FAIL;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
        return ENPU_FAIL;
    }
    return ENPU_SUCCESS;
}

static int mcs_create_file_lock_base_dir(void)
{
    const char *path = mcs_mem_lock_path();
    if (path == NULL) {
        LOG_ERROR("lock path is NULL.");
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

    int ret = mcs_mkdir_recursive(dir, MCS_DIR_MODE);
    if (ret != ENPU_SUCCESS) {
        char errbuf[128] = {0};
        const char *error = strerror_r(errno, errbuf, sizeof(errbuf));
        LOG_ERROR("create %s failed, err is %s.", dir, error != NULL ? error : "unknown error");
        return ENPU_FAIL;
    }
    LOG_INFO("create %s success", dir);
    return ENPU_SUCCESS;
}

int memory_limiter_init(void)
{
    return mcs_create_file_lock_base_dir();
}

bool memory_check(size_t requested)
{
    size_t used = 0;
    int ret = get_mem_used(&used);
    COMMON_CHECK_COND_RETURN(ret != 0, false, "get mem used failed.");
    size_t quota = get_mem_limit_quota();
    size_t total;
    bool overflow = __builtin_add_overflow(requested, used, &total);
    COMMON_CHECK_COND_RETURN(overflow, false,
                             "User requested mem size too big! Request:%zu B, used:%zu B, quota:%zu B.", requested,
                             used, quota);
    COMMON_CHECK_COND_RETURN((total > quota), false, "Out of memory! Request:%zu B, used:%zu B, quota:%zu B.",
                             requested, used, quota);
    return true;
}

int guard_memory(size_t requested)
{
    mcs_file_lock_t lock = mcs_file_lock_create();
    if (!lock.held) {
        fprintf(stderr, "COMMON: Guard memory failed to create file lock.\n");
        return ACL_ERROR_FAILURE;
    }

    bool allowed = memory_check(requested);
    mcs_file_lock_destroy(&lock);
    if (!allowed) {
        fprintf(stderr, "COMMON: Guard memory out of memory error for requested:%zu\n", requested);
        return ACL_ERROR_STORAGE_OVER_LIMIT;
    }
    return 0;
}
