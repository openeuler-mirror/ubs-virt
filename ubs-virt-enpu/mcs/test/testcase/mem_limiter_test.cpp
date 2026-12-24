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

#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <climits>
#include <cstdint>
#include <thread>
#include <vector>

#include "ascend_compat.h"
#include "dcmi_stub.h"
#include "mcs_config.h"
#include "mcs_dcmi.h"
#include "mem_limiter.h"
#include "runtime_stub.h"

namespace {
constexpr size_t kMb = 1024UL * 1024UL;

void SetUsed(size_t used)
{
    g_stub_dcmi_proc_count = 1;
    g_stub_dcmi_proc_sizes[0] = used;
}

class DcmiTestEnvironment : public testing::Environment {
public:
    void SetUp() override
    {
        reset_runtime_stub();
        ASSERT_EQ(memory_limiter_init(), 0);
        ASSERT_EQ(mcs_dcmi_soc_init(), 0);
        ASSERT_EQ(mcs_dcmi_device_init(0), 0);
    }
};

testing::Environment *const g_dcmi_environment = testing::AddGlobalTestEnvironment(new DcmiTestEnvironment);

class MemLimiterTest : public testing::Test {
protected:
    void SetUp() override
    {
        reset_runtime_stub();
        g_mcs_config.memory_quota = 1;
        ASSERT_EQ(memory_limiter_init(), 0);
    }
};

TEST_F(MemLimiterTest, ConvertsQuotaFromMegabytesToBytes)
{
    EXPECT_EQ(get_mem_limit_quota(), kMb);
    EXPECT_EQ(get_mem_used(nullptr), -1);
}

TEST_F(MemLimiterTest, QueriesAggregateUsageAcrossProcesses)
{
    g_stub_dcmi_proc_count = 2;
    g_stub_dcmi_proc_sizes[0] = 100;
    g_stub_dcmi_proc_sizes[1] = 50;

    size_t used = 0;
    ASSERT_EQ(get_mem_used(&used), 0);
    EXPECT_EQ(used, 150U);
}

TEST_F(MemLimiterTest, ChecksQuotaBoundaryAndOverflow)
{
    SetUsed(kMb);
    EXPECT_TRUE(memory_check(0));
    EXPECT_FALSE(memory_check(1));
    EXPECT_EQ(guard_memory(1), ACL_ERROR_STORAGE_OVER_LIMIT);

    SetUsed(SIZE_MAX / 2);
    EXPECT_FALSE(memory_check(SIZE_MAX));
    EXPECT_EQ(guard_memory(SIZE_MAX), ACL_ERROR_STORAGE_OVER_LIMIT);
}

TEST_F(MemLimiterTest, GuardMemoryReturnsSuccessAtAndBelowQuota)
{
    SetUsed(0);
    EXPECT_EQ(guard_memory(0), 0);
    EXPECT_EQ(guard_memory(kMb), 0);

    SetUsed(1);
    EXPECT_EQ(guard_memory(kMb - 1), 0);
    EXPECT_EQ(guard_memory(kMb), ACL_ERROR_STORAGE_OVER_LIMIT);
}

TEST_F(MemLimiterTest, RejectsAllocationWhenDcmiQueryFails)
{
    g_stub_dcmi_query_return = 17;
    size_t used = 1;
    EXPECT_NE(get_mem_used(&used), 0);
    EXPECT_EQ(used, 0U);
    EXPECT_FALSE(memory_check(1));
    EXPECT_EQ(guard_memory(1), ACL_ERROR_STORAGE_OVER_LIMIT);
}

TEST_F(MemLimiterTest, RejectsIncompleteOrOverflowingDcmiResults)
{
    g_stub_dcmi_proc_count = MCS_STUB_DCMI_MAX_PROCS;
    EXPECT_EQ(get_mem_used(nullptr), -1);
    size_t used = 0;
    EXPECT_NE(get_mem_used(&used), 0);

    g_stub_dcmi_proc_count = 2;
    g_stub_dcmi_proc_sizes[0] = ULONG_MAX;
    g_stub_dcmi_proc_sizes[1] = 1;
    EXPECT_NE(get_mem_used(&used), 0);
}

TEST_F(MemLimiterTest, LockDirectoryInitializationIsIdempotent)
{
    EXPECT_EQ(memory_limiter_init(), 0);
}

TEST_F(MemLimiterTest, GuardMemorySerializesConcurrentChecks)
{
    constexpr int kThreadCount = 4;
    constexpr int kChecksPerThread = 8;
    SetUsed(0);
    g_stub_dcmi_query_delay_us = 1000;

    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreadCount; ++i) {
        threads.emplace_back([&]() {
            for (int j = 0; j < kChecksPerThread; ++j) {
                if (guard_memory(1) != 0) {
                    ++failures;
                }
            }
        });
    }
    for (auto &thread : threads) {
        thread.join();
    }

    EXPECT_EQ(failures.load(), 0);
    EXPECT_EQ(g_stub_dcmi_query_calls, kThreadCount * kChecksPerThread);
    EXPECT_EQ(g_stub_dcmi_query_max_active, 1);
}

TEST(DcmiInitTest, SupportsAscend950AndV2AggregateQueries)
{
    EXPECT_EXIT(
        {
            reset_runtime_stub();
            g_stub_soc_version = "Ascend950";
            if (mcs_dcmi_soc_init() != 0 || mcs_dcmi_device_init(0) != 0) {
                _exit(1);
            }

            g_stub_dcmi_proc_count = 2;
            g_stub_dcmi_proc_sizes[0] = 128;
            g_stub_dcmi_proc_sizes[1] = 256;
            size_t used = 0;
            _exit(get_mem_used(&used) == 0 && used == 384U ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");
}

TEST(DcmiInitTest, RejectsInvalidInputAndInitializationFailures)
{
    EXPECT_EXIT(
        {
            reset_runtime_stub();
            _exit(mcs_dcmi_device_init(-1) != 0 ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");

    EXPECT_EXIT(
        {
            reset_runtime_stub();
            g_stub_dcmi_init_return = 7;
            int ret = mcs_dcmi_soc_init() == 0 ? mcs_dcmi_device_init(0) : -1;
            _exit(ret != 0 ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");

    EXPECT_EXIT(
        {
            reset_runtime_stub();
            g_stub_dcmi_map_return = 8;
            int ret = mcs_dcmi_soc_init() == 0 ? mcs_dcmi_device_init(0) : -1;
            _exit(ret != 0 ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");

    EXPECT_EXIT(
        {
            reset_runtime_stub();
            g_stub_soc_version = "Ascend950";
            g_stub_dcmi_list_return = 9;
            int ret = mcs_dcmi_soc_init() == 0 ? mcs_dcmi_device_init(0) : -1;
            _exit(ret != 0 ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");

    EXPECT_EXIT(
        {
            reset_runtime_stub();
            g_stub_soc_version = "Ascend950";
            g_stub_dcmi_device_count = 0;
            int ret = mcs_dcmi_soc_init() == 0 ? mcs_dcmi_device_init(0) : -1;
            _exit(ret != 0 ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");
}
} // namespace
