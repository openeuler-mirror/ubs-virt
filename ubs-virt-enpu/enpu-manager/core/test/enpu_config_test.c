/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * enpu-manager is licensed under Mulan PSL v2.
 */
#include "enpu_config.h"
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "shm_manager.h"

static void write_config(const char *path, const char *content)
{
    FILE *file = fopen(path, "w");
    assert(file != NULL);
    assert(fputs(content, file) >= 0);
    assert(fclose(file) == 0);
}

typedef struct {
    const char *path;
    int calls;
} config_save_context_t;

static int save_test_ratio(void *data)
{
    config_save_context_t *context = data;
    double ratios[MAX_NPU_PER_NODE] = {2.0};
    context->calls++;
    return enpu_config_write_oversub_ratio(context->path, ratios, 1);
}

static void test_pool_preserved_when_backup_fails(void)
{
    char dir[] = "/tmp/enpu-manager-backup-test-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char path[sizeof(dir) + sizeof("/config")];
    char backup[sizeof(path) + sizeof(".bak")];
    const char original[] = "oversub-ratio=1.0\n";
    assert(snprintf(path, sizeof(path), "%s/config", dir) > 0);
    assert(snprintf(backup, sizeof(backup), "%s.bak", path) > 0);
    write_config(path, original);
    assert(mkdir(backup, 0700) == 0);

    const int phy_id = 0;
    const uint64_t pool_size = 1024 * 1024;
    shm_state_t *state = calloc(1, sizeof(*state));
    assert(state != NULL);
    atomic_init(&state->swap_pool_generation, 0);
    assert(pthread_mutex_init(&state->swap_in_mutex, NULL) == 0);
    assert(shm_swap_buffer_pool_update(state, phy_id, pool_size, NULL, NULL) == ENPU_SUCCESS);
    char old_name[sizeof(state->swap_pool_name)];
    memcpy(old_name, state->swap_pool_name, sizeof(old_name));
    const uint_fast32_t old_generation = atomic_load(&state->swap_pool_generation);
    swap_buffer_status_t old_status = {0};
    assert(shm_swap_buffer_pool_get_status(phy_id, &old_status) == ENPU_SUCCESS);

    config_save_context_t context = {.path = path};
    assert(shm_swap_buffer_pool_update(state, phy_id, 2 * pool_size, save_test_ratio, &context) == ENPU_FAIL);
    assert(context.calls == 1);
    assert(atomic_load(&state->swap_pool_generation) == old_generation);
    assert(strcmp(state->swap_pool_name, old_name) == 0);
    swap_buffer_status_t status = {0};
    assert(shm_swap_buffer_pool_get_status(phy_id, &status) == ENPU_SUCCESS);
    assert(status.total == old_status.total && status.used == old_status.used && status.free == old_status.free);

    FILE *file = fopen(path, "r");
    assert(file != NULL);
    char contents[sizeof(original)] = {0};
    assert(fread(contents, 1, sizeof(original) - 1, file) == sizeof(original) - 1);
    assert(strcmp(contents, original) == 0 && fgetc(file) == EOF && !ferror(file));
    assert(fclose(file) == 0);
    DIR *files = opendir(dir);
    assert(files != NULL);
    struct dirent *entry;
    while ((entry = readdir(files)) != NULL) {
        assert(strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 ||
               strcmp(entry->d_name, "config") == 0 || strcmp(entry->d_name, "config.bak") == 0);
    }
    assert(closedir(files) == 0);

    assert(shm_swap_buffer_pool_deinit(state, phy_id, false) == ENPU_SUCCESS);
    assert(pthread_mutex_destroy(&state->swap_in_mutex) == 0);
    free(state);
    assert(unlink(path) == 0);
    assert(rmdir(backup) == 0);
    assert(rmdir(dir) == 0);
}

int main(void)
{
    char path[] = "/tmp/enpu-manager-config-test-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    assert(close(fd) == 0);

    write_config(path, "  # config_dir=/tmp/enpu\n\nsocket_path = /tmp/enpu-manager-test.sock\n");
    enpu_config_t *config = enpu_config_load(path);
    assert(config != NULL);
    assert(strcmp(config->socket_path, "/tmp/enpu-manager-test.sock") == 0);
    assert(enpu_config_destroy(config) == ENPU_SUCCESS);

    write_config(path, "socket_path\t=\t/tmp/enpu-manager-tab-test.sock\n");
    config = enpu_config_load(path);
    assert(config != NULL);
    assert(strcmp(config->socket_path, "/tmp/enpu-manager-tab-test.sock") == 0);
    assert(enpu_config_destroy(config) == ENPU_SUCCESS);

    write_config(path, "config_dir=/tmp/enpu\n");
    assert(enpu_config_load(path) == NULL);

    write_config(path, "# keep this comment\nshare-strategy = compact # old value\nlog_level=info\n");
    assert(enpu_config_update_value(path, "share-strategy", "anti-fragment") == ENPU_SUCCESS);
    assert(enpu_config_update_value(path, "swap-pre-watermark", "85") == ENPU_SUCCESS);
    assert(enpu_config_update_value(path, "unknown", "1") == ENPU_INVALID_PARAM);
    config = enpu_config_load(path);
    assert(config != NULL);
    assert(strcmp(config->share_strategy, "anti-fragment") == 0);
    assert(config->swap_pre_watermark == 85);
    assert(strcmp(config->log_level, "info") == 0);
    assert(enpu_config_destroy(config) == ENPU_SUCCESS);
    FILE *updated = fopen(path, "r");
    assert(updated != NULL);
    char contents[256] = {0};
    assert(fread(contents, 1, sizeof(contents) - 1, updated) > 0);
    assert(strstr(contents, "# keep this comment") != NULL);
    assert(strstr(contents, "share-strategy=anti-fragment") != NULL);
    assert(strstr(contents, "swap-pre-watermark=85") != NULL);
    assert(fclose(updated) == 0);

    assert(unlink(path) == 0);
    test_pool_preserved_when_backup_fails();
    return 0;
}
