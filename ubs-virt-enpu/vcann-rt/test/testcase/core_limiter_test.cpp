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

#include <fcntl.h>
#include <gtest/gtest.h>
#include <runtime/rt.h>
#include <sys/file.h>
#include <unistd.h>
#include <atomic>
#include <cerrno>
#include <future>
#include <mockcpp/mockcpp.hpp>
#include <thread>

#include "common.h"
#include "core_limiter.h"
#include "hash_map.h"
#include "log.h"
#include "mem_limiter.h"
#include "npu_manager.h"
#include "runtime_hook.h"
#include "runtime_stub.h"
#include "securec.h"
#include "stream_drain.h"
#include "vnpu_stats.h"

extern "C" {
// Globals defined in core_limiter.c needed for state inspection.
extern cache_streams_t g_cache_streams;
extern HashMap *stream_map;
extern HashMap *event_map;
extern vnpu_time_slice_sched_t *g_vnpu_sched_context;
extern uint8_t g_vnpu_id;
extern std::atomic<bool> g_sched_locking;
extern pthread_mutex_t g_sched_mutex;

// Internal helpers used by the stream/event capture state machine.
bool is_vnpu_alive(int vnpu_id);
bool check_timeout(atomic_uint_fast64_t *timestamp, uint64_t timeout_period);
bool priority_admission_allowed(const vnpu_time_slice_sched_t *sched, uint8_t priority, uint64_t now);
// restore_streams is external-linkage in core_limiter.c but not declared in any public header.
void restore_streams(rtStream_t stream);
}

class CoreLimiterTest : public testing::Test {
protected:
    static void SetUpTestCase()
    {
        std::cout << "Core Limiter test start" << std::endl;
    }

    static void TearDownTestCase()
    {
        std::cout << "Core Limiter test end" << std::endl;
    }

    void SetUp()
    {
        (void)sprintf_s(g_log_config.log_dir, sizeof(g_log_config.log_dir), "%s", "../__build/log/enpu/");
        fd_ = open(stub_lock_path(), O_CREAT | O_RDONLY, 0755); // ut中的memctl.lock文件,设置为755权限
        MOCKER(lock_path).stubs().will(invoke(stub_lock_path));
        MOCKER(enpu_load_config).stubs().will(invoke(stub_enpu_load_config));
        enpu_global_init();
        MOCKER(load_rt_libraries).stubs().will(invoke(stub_load_rt_libraries));
    }
    void TearDown() override
    {
        g_cache_streams.num_streams = 0;
        if (fd_ >= 0) {
            close(fd_);
            fd_ = -1;
        }
        GlobalMockObject::verify();
        GlobalMockObject::reset();
    }

private:
    int fd_ = -1;
};

TEST_F(CoreLimiterTest, npu_utilization_monitor_thread_test)
{
    int owner_now = atomic_load(&g_vnpu_sched_context->owner);
    atomic_store(&g_vnpu_sched_context->owner, get_vnpu_id());
    check_and_borrow_timeslice(get_vnpu_id());
    int owner_invalid = 17;
    atomic_store(&g_vnpu_sched_context->owner, owner_invalid); // stop npu_utilization_monitor_thread
    atomic_store(&g_vnpu_sched_context->owner, owner_now);     // recover owner
    ns_sleep(WAITING_SLEEP_PERIOD);

    int slide_windows_len = atomic_load(&g_vnpu_sched_context->slide_window_len);
    if (slide_windows_len > 0) {
        bool ret = slide_window_check(get_vnpu_id());
        EXPECT_EQ(ret, true);
    } else {
        bool ret = slide_window_check(get_vnpu_id());
        EXPECT_EQ(ret, false);
    }
    atomic_store(&g_vnpu_sched_context->slide_window_len, 0);
}

TEST_F(CoreLimiterTest, calculate_alive_vnpu_num_test)
{
    int32_t count = calculate_alive_vnpu_num();
    EXPECT_EQ(count, 1);
}

// ns_now must be strictly increasing across two calls.
TEST_F(CoreLimiterTest, ns_now_monotonic)
{
    uint64_t t1 = ns_now();
    uint64_t t2 = ns_now();
    EXPECT_GE(t2, t1);
}

// add_stream inserts a new stream pointer into stream_map exactly once.
TEST_F(CoreLimiterTest, add_stream_basic)
{
    void *stm = reinterpret_cast<void *>(0x1001);
    g_cache_streams.num_streams = 0;
    add_stream(stm);
    EXPECT_EQ(hashmap_contains(stream_map, stm), 1);
}

// add_stream on an already-contained stream is a no-op (no duplicate entry).
TEST_F(CoreLimiterTest, add_stream_idempotent)
{
    void *stm = reinterpret_cast<void *>(0x1002);
    g_cache_streams.num_streams = 0;
    add_stream(stm);
    size_t size_after_first = hashmap_size(stream_map);
    add_stream(stm);
    EXPECT_EQ(hashmap_size(stream_map), size_after_first);
}

// remove_stream removes the stream from both g_cache_streams and stream_map.
TEST_F(CoreLimiterTest, remove_stream_basic)
{
    void *stm = reinterpret_cast<void *>(0x1003);
    g_cache_streams.num_streams = 0;
    restore_streams(stm);
    remove_stream(NULL, stm);
    EXPECT_EQ(hashmap_contains(stream_map, stm), 0);
}

TEST_F(CoreLimiterTest, ContextTeardownClearsAllCachedStreamsOnlyOnSuccess)
{
    auto fail = +[](aclrtContext) -> aclError {
        return ACL_ERROR_INVALID_PARAM;
    };
    auto success = +[](aclrtContext) -> aclError {
        return ACL_RT_SUCCESS;
    };
    auto context = reinterpret_cast<aclrtContext>(0x4001);
    auto first = reinterpret_cast<rtStream_t>(0x4101);
    auto second = reinterpret_cast<rtStream_t>(0x4102);
    ASSERT_EQ(pthread_mutex_lock(&g_sched_mutex), 0);
    restore_streams(first);
    restore_streams(second);
    EXPECT_EQ(destroy_tracked_context(context, nullptr), ACL_ERROR_FAILURE);
    EXPECT_EQ(destroy_tracked_context(context, fail), ACL_ERROR_INVALID_PARAM);
    EXPECT_EQ(g_cache_streams.num_streams, 2);
    EXPECT_TRUE(hashmap_contains(stream_map, first));
    EXPECT_TRUE(hashmap_contains(stream_map, second));
    EXPECT_EQ(destroy_tracked_context(context, success), ACL_RT_SUCCESS);
    EXPECT_FALSE(hashmap_contains(stream_map, first));
    EXPECT_FALSE(hashmap_contains(stream_map, second));
    EXPECT_EQ(g_cache_streams.num_streams, 0);
    restore_streams(second);
    EXPECT_EQ(g_cache_streams.num_streams, 1);
    EXPECT_TRUE(hashmap_contains(stream_map, second));
    remove_stream(nullptr, second);
    pthread_mutex_unlock(&g_sched_mutex);
}

TEST_F(CoreLimiterTest, ContextTeardownBlocksAllStreamsAndResumesAfterFailure)
{
    static int syncCount;
    auto sync = +[](rtStream_t) -> rtError_t {
        ++syncCount;
        return RT_ERROR_NONE;
    };
    auto destroy = +[](aclrtContext) -> aclError {
        bool complete = true;
        scheduler_drain_turn(atomic_load(&g_vnpu_sched_context->vnpu_schedule_turn[g_vnpu_id]), &complete);
        EXPECT_FALSE(complete);
        EXPECT_EQ(syncCount, 0);
        EXPECT_EQ(g_cache_streams.num_streams, 2);
        return ACL_ERROR_INVALID_PARAM;
    };
    ASSERT_EQ(pthread_mutex_lock(&g_sched_mutex), 0);
    int owner = atomic_exchange(&g_vnpu_sched_context->owner, static_cast<int>(g_vnpu_id));
    bool locking = atomic_exchange(&g_sched_locking, false);
    auto &synchronize = rt_library_entry[HOOK_rtStreamSynchronize].func_ptr;
    auto savedSync = synchronize;
    synchronize = reinterpret_cast<void *>(sync);
    syncCount = 0;
    restore_streams(reinterpret_cast<rtStream_t>(0x4202));
    restore_streams(reinterpret_cast<rtStream_t>(0x4201));
    auto context = reinterpret_cast<aclrtContext>(0x4001);
    EXPECT_EQ(destroy_tracked_context(context, destroy), ACL_ERROR_INVALID_PARAM);
    bool complete = false;
    scheduler_drain_turn(atomic_load(&g_vnpu_sched_context->vnpu_schedule_turn[g_vnpu_id]), &complete);
    EXPECT_EQ(syncCount, 2);
    EXPECT_EQ(g_cache_streams.num_streams, 0);
    synchronize = savedSync;
    atomic_store(&g_sched_locking, locking);
    atomic_store(&g_vnpu_sched_context->owner, owner);
    pthread_mutex_unlock(&g_sched_mutex);
}

TEST_F(CoreLimiterTest, DeviceTeardownInvalidatesStreamsOnlyAfterSuccessfulReset)
{
    auto stream = reinterpret_cast<rtStream_t>(0x1014);
    auto reset = +[](int32_t) -> aclError {
        return ACL_RT_SUCCESS;
    };
    auto fail = +[](int32_t) -> aclError {
        return ACL_ERROR_INVALID_PARAM;
    };
    ASSERT_EQ(pthread_mutex_lock(&g_sched_mutex), 0);
    restore_streams(stream);
    EXPECT_EQ(run_device_teardown(0, nullptr), ACL_ERROR_FAILURE);
    EXPECT_EQ(run_device_teardown(1, reset), ACL_RT_SUCCESS);
    EXPECT_EQ(run_device_teardown(0, fail), ACL_ERROR_INVALID_PARAM);
    EXPECT_TRUE(hashmap_contains(stream_map, stream));
    EXPECT_EQ(run_device_teardown(0, reset), ACL_RT_SUCCESS);
    EXPECT_FALSE(hashmap_contains(stream_map, stream));
    EXPECT_EQ(g_cache_streams.num_streams, 0);
    restore_streams(stream);
    EXPECT_TRUE(hashmap_contains(stream_map, stream));
    remove_stream(nullptr, stream);
    pthread_mutex_unlock(&g_sched_mutex);
}

TEST_F(CoreLimiterTest, NestedResetKeepsDrainBlockedUntilOuterTeardownReturns)
{
    auto teardown = +[](int32_t device) -> aclError {
        auto nested = +[](int32_t) -> aclError {
            return ACL_RT_SUCCESS;
        };
        EXPECT_EQ(run_device_teardown(device, nested), ACL_RT_SUCCESS);
        auto stream = reinterpret_cast<rtStream_t>(0x1015);
        restore_streams(stream);
        bool complete = true;
        scheduler_drain_turn(atomic_load(&g_vnpu_sched_context->vnpu_schedule_turn[g_vnpu_id]), &complete);
        EXPECT_FALSE(complete);
        EXPECT_TRUE(atomic_load(&g_sched_locking));
        EXPECT_TRUE(hashmap_contains(stream_map, stream));
        return ACL_RT_SUCCESS;
    };
    ASSERT_EQ(pthread_mutex_lock(&g_sched_mutex), 0);
    int owner = atomic_exchange(&g_vnpu_sched_context->owner, static_cast<int>(g_vnpu_id));
    bool locking = atomic_exchange(&g_sched_locking, false);
    EXPECT_EQ(run_device_teardown(0, teardown), ACL_RT_SUCCESS);
    EXPECT_EQ(g_cache_streams.num_streams, 0);
    atomic_store(&g_sched_locking, locking);
    atomic_store(&g_vnpu_sched_context->owner, owner);
    pthread_mutex_unlock(&g_sched_mutex);
}

TEST_F(CoreLimiterTest, StreamDestroyRetainsTrackingOnDrainFailure)
{
    rtStream_t stream = reinterpret_cast<rtStream_t>(0x1010);
    MOCKER(stream_drain_wait_stream).expects(once()).will(returnValue(false));
    ASSERT_EQ(pthread_mutex_lock(&g_sched_mutex), 0);
    add_stream(stream);
    auto destroy = +[](rtStream_t) -> aclError {
        ADD_FAILURE() << "Runtime destroy called before drain released the stream";
        return ACL_RT_SUCCESS;
    };

    EXPECT_EQ(destroy_tracked_stream(stream, destroy), ACL_ERROR_FAILURE);
    EXPECT_TRUE(hashmap_contains(stream_map, stream));
    remove_stream(nullptr, stream);
    pthread_mutex_unlock(&g_sched_mutex);
}

TEST_F(CoreLimiterTest, StreamDestroyRemovesTrackingOnlyOnSuccess)
{
    rtStream_t stream = reinterpret_cast<rtStream_t>(0x1011);
    ASSERT_EQ(pthread_mutex_lock(&g_sched_mutex), 0);
    add_stream(stream);
    auto failedDestroy = +[](rtStream_t) -> aclError {
        return ACL_ERROR_INVALID_PARAM;
    };
    auto successfulDestroy = +[](rtStream_t) -> aclError {
        return ACL_RT_SUCCESS;
    };

    EXPECT_EQ(destroy_tracked_stream(stream, failedDestroy), ACL_ERROR_INVALID_PARAM);
    EXPECT_TRUE(hashmap_contains(stream_map, stream));
    EXPECT_EQ(destroy_tracked_stream(stream, successfulDestroy), ACL_RT_SUCCESS);
    EXPECT_FALSE(hashmap_contains(stream_map, stream));
    pthread_mutex_unlock(&g_sched_mutex);
}

TEST_F(CoreLimiterTest, StreamDestroyDiscardsTrackingAddedWhileWaitingForDrain)
{
    rtStream_t stream = reinterpret_cast<rtStream_t>(0x1012);
    auto waitForDrain = +[](rtStream_t pending) -> bool {
        restore_streams(pending);
        return true;
    };
    MOCKER(stream_drain_wait_stream).expects(once()).will(invoke(waitForDrain));
    ASSERT_EQ(pthread_mutex_lock(&g_sched_mutex), 0);
    int initialStreamCount = g_cache_streams.num_streams;
    auto destroy = +[](rtStream_t) -> aclError {
        return ACL_RT_SUCCESS;
    };

    EXPECT_EQ(destroy_tracked_stream(stream, destroy), ACL_RT_SUCCESS);
    EXPECT_FALSE(hashmap_contains(stream_map, stream));
    EXPECT_EQ(g_cache_streams.num_streams, initialStreamCount);
    remove_stream(nullptr, stream);
    pthread_mutex_unlock(&g_sched_mutex);
}

TEST_F(CoreLimiterTest, StreamDestroyPreservesCaptureOnReusedHandle)
{
    rtStream_t stream = reinterpret_cast<rtStream_t>(0x1013);
    MOCKER(stream_drain_wait_stream).expects(once()).will(returnValue(true));
    ASSERT_EQ(pthread_mutex_lock(&g_sched_mutex), 0);
    add_stream(stream);
    bool oldCapture = true;
    set_stream_capture(&oldCapture, stream);
    pthread_mutex_unlock(&g_sched_mutex);

    static std::promise<void> runtimeReleasesHandle;
    runtimeReleasesHandle = std::promise<void>();
    auto released = runtimeReleasesHandle.get_future();
    std::promise<int> captureAttemptsLock;
    static std::future<int> attempted;
    attempted = captureAttemptsLock.get_future();
    static bool runtimeCalled;
    runtimeCalled = false;

    std::thread captureThread([&] {
        released.wait();
        int rc = pthread_mutex_trylock(&g_sched_mutex);
        if (rc != 0) {
            captureAttemptsLock.set_value(rc);
            ASSERT_EQ(rc, EBUSY);
            ASSERT_EQ(pthread_mutex_lock(&g_sched_mutex), 0);
        }
        add_stream(stream);
        bool capture = true;
        set_stream_capture(&capture, stream);
        pthread_mutex_unlock(&g_sched_mutex);
        if (rc == 0) {
            // Without serialization, the capture update can finish before destroy returns.
            captureAttemptsLock.set_value(rc);
        }
    });
    auto destroy = +[](rtStream_t) -> aclError {
        runtimeCalled = true;
        runtimeReleasesHandle.set_value();
        EXPECT_EQ(attempted.get(), EBUSY);
        return ACL_RT_SUCCESS;
    };

    EXPECT_EQ(destroy_tracked_stream(stream, destroy), ACL_RT_SUCCESS);
    if (!runtimeCalled) {
        runtimeReleasesHandle.set_value();
    }
    captureThread.join();
    EXPECT_TRUE(stream_is_capturing(stream));
    remove_stream(nullptr, stream);
}

// remove_stream on a non-cached stream is a silent no-op.
TEST_F(CoreLimiterTest, remove_stream_not_in_cache)
{
    MOCKER(hashmap_remove).expects(never());
    void *stm = reinterpret_cast<void *>(0x1004);
    g_cache_streams.num_streams = 0;
    remove_stream(NULL, stm);
    EXPECT_EQ(hashmap_contains(stream_map, stm), 0);
}

// set_stream_capture(true) marks the stream as captured in stream_map.
TEST_F(CoreLimiterTest, set_stream_capture_true)
{
    void *stm = reinterpret_cast<void *>(0x2001);
    g_cache_streams.num_streams = 0;
    bool capture = true;
    set_stream_capture(&capture, stm);
    bool stored = false;
    EXPECT_EQ(hashmap_get_capture_status(stream_map, stm, &stored), 0);
    EXPECT_TRUE(stored);
    hashmap_remove(stream_map, stm);
}

// set_stream_capture(false) resets capture status on streams pointing at head.
TEST_F(CoreLimiterTest, set_stream_capture_false)
{
    void *head = reinterpret_cast<void *>(0x2002);
    void *other = reinterpret_cast<void *>(0x2003);
    g_cache_streams.num_streams = 0;
    restore_streams(head);
    restore_streams(other);
    // Mark other as part of head's capture chain (head ptr, capture=true).
    hashmap_put(stream_map, other, head, true);
    // Pre-condition: other is in capture mode before clearing.
    bool pre_stored = false;
    hashmap_get_capture_status(stream_map, other, &pre_stored);
    EXPECT_TRUE(pre_stored);
    bool capture = false;
    set_stream_capture(&capture, head);
    bool stored = false;
    hashmap_get_capture_status(stream_map, other, &stored);
    EXPECT_FALSE(stored);
}

// set_event_create_status inserts a new event into event_map with ptr=NULL.
TEST_F(CoreLimiterTest, set_event_create_status)
{
    void *evt = reinterpret_cast<void *>(0x3001);
    size_t size_before = hashmap_size(event_map);
    set_event_create_status(evt);
    EXPECT_EQ(hashmap_size(event_map), size_before + 1);
    void *ptr = nullptr;
    hashmap_get_ptr(event_map, evt, &ptr);
    EXPECT_EQ(ptr, nullptr);
}

// set_event_record_status copies the head-stream pointer when stm is in capture.
TEST_F(CoreLimiterTest, set_event_record_status_propagates_capture)
{
    void *head = reinterpret_cast<void *>(0x3002);
    void *evt = reinterpret_cast<void *>(0x3003);
    g_cache_streams.num_streams = 0;
    add_stream(head);
    hashmap_put(stream_map, head, head, true);
    set_event_create_status(evt);
    set_event_record_status(evt, head);
    MapValue v;
    hashmap_get(event_map, evt, &v);
    EXPECT_EQ(v.ptr, head);
    EXPECT_TRUE(v.capture_status);
}

// set_event_destroy_status removes the event from event_map.
TEST_F(CoreLimiterTest, set_event_destroy_status)
{
    void *evt = reinterpret_cast<void *>(0x3004);
    set_event_create_status(evt);
    EXPECT_EQ(hashmap_contains(event_map, evt), 1);
    set_event_destroy_status(evt);
    EXPECT_EQ(hashmap_contains(event_map, evt), 0);
}

// set_event_wait_status propagates capture to waiting stm when event is in capture.
TEST_F(CoreLimiterTest, set_event_wait_status_propagates)
{
    void *head = reinterpret_cast<void *>(0x3005);
    void *evt = reinterpret_cast<void *>(0x3006);
    void *waiter = reinterpret_cast<void *>(0x3007);
    g_cache_streams.num_streams = 0;
    add_stream(waiter);
    set_event_create_status(evt);
    // Mark the event as belonging to the head capture chain.
    hashmap_put(event_map, evt, head, true);
    set_event_wait_status(evt, waiter);
    MapValue v;
    hashmap_get(stream_map, waiter, &v);
    EXPECT_EQ(v.ptr, head);
    EXPECT_TRUE(v.capture_status);
}

// set_event_wait_status does nothing when event has no head-stream.
TEST_F(CoreLimiterTest, set_event_wait_status_no_op)
{
    void *evt = reinterpret_cast<void *>(0x3008);
    void *waiter = reinterpret_cast<void *>(0x3009);
    g_cache_streams.num_streams = 0;
    add_stream(waiter);
    set_event_create_status(evt);
    set_event_wait_status(evt, waiter);
    // waiter should not have been marked as captured.
    MapValue v;
    int rc = hashmap_get(stream_map, waiter, &v);
    if (rc == 0) {
        EXPECT_FALSE(v.capture_status);
    }
}

// is_vnpu_alive returns false for out-of-range vnpu_id.
TEST_F(CoreLimiterTest, is_vnpu_alive_boundary)
{
    EXPECT_FALSE(is_vnpu_alive(-1));
    EXPECT_FALSE(is_vnpu_alive(MAX_VNPU));
    EXPECT_FALSE(is_vnpu_alive(MAX_VNPU + 1));
}

// is_vnpu_alive returns true for g_vnpu_id after enpu_global_init (alive-flush thread).
TEST_F(CoreLimiterTest, is_vnpu_alive_self)
{
    // Retry to handle race with the alive-flush thread (period: ~1ms).
    bool alive = false;
    for (int i = 0; i < 100 && !alive; ++i) {
        alive = is_vnpu_alive(g_vnpu_id);
        if (!alive) {
            usleep(100);
        }
    }
    EXPECT_TRUE(alive);
}

// Best-effort bypasses quota scheduling when there is no competing demand.
TEST_F(CoreLimiterTest, core_limiter_best_effort_no_op)
{
    MOCKER(is_core_limit).stubs().will(returnValue(false));
    // Should return immediately without blocking.
    core_limiter(nullptr, nullptr, nullptr);
    SUCCEED();
}

TEST_F(CoreLimiterTest, high_priority_best_effort_records_submission_demand)
{
    MOCKER(is_core_limit).stubs().will(returnValue(false));
    MOCKER(get_vnpu_priority).stubs().will(returnValue((uint8_t)VNPU_PRIORITY_HIGH));
    uint64_t before = ns_now();

    core_limiter(nullptr, nullptr, nullptr);

    EXPECT_GE(atomic_load(&g_vnpu_sched_context->last_kernel_time_ns[g_vnpu_id]), before);
}

class PriorityAdmissionTest : public testing::Test {
protected:
    void SetUp() override
    {
        for (int i = 0; i < MAX_VNPU; ++i) {
            atomic_store(&sched_.vnpu_priority[i], VNPU_PRIORITY_NORMAL);
            atomic_store(&sched_.last_alive_time_ns[i], 0);
            atomic_store(&sched_.last_kernel_time_ns[i], 0);
        }
    }

    void publish(uint8_t priority, uint64_t alive, uint64_t task)
    {
        atomic_store(&sched_.vnpu_priority[1], priority);
        atomic_store(&sched_.last_alive_time_ns[1], alive);
        atomic_store(&sched_.last_kernel_time_ns[1], task);
    }

    vnpu_time_slice_sched_t sched_{};
    const uint64_t normal_window_ = 10 * VNPU_NORMAL_FAIRNESS_PERIOD + VNPU_NORMAL_FAIRNESS_WINDOW - 1;
    const uint64_t high_window_ = 10 * VNPU_NORMAL_FAIRNESS_PERIOD + VNPU_NORMAL_FAIRNESS_WINDOW;
};

TEST_F(PriorityAdmissionTest, alive_high_priority_without_tasks_does_not_throttle_normal)
{
    publish(VNPU_PRIORITY_HIGH, high_window_, 0);
    EXPECT_TRUE(priority_admission_allowed(&sched_, VNPU_PRIORITY_NORMAL, high_window_));
}

TEST_F(PriorityAdmissionTest, idle_high_priority_releases_normal_even_with_fresh_heartbeat)
{
    publish(VNPU_PRIORITY_HIGH, high_window_, high_window_ - VNPU_NO_TASK_TIMEOUT_PERIOD - 1);
    EXPECT_TRUE(priority_admission_allowed(&sched_, VNPU_PRIORITY_NORMAL, high_window_));
}

TEST_F(PriorityAdmissionTest, active_high_priority_preserves_normal_window)
{
    publish(VNPU_PRIORITY_HIGH, normal_window_, normal_window_);
    EXPECT_TRUE(priority_admission_allowed(&sched_, VNPU_PRIORITY_NORMAL, normal_window_));
    publish(VNPU_PRIORITY_HIGH, high_window_, high_window_);
    EXPECT_FALSE(priority_admission_allowed(&sched_, VNPU_PRIORITY_NORMAL, high_window_));
}

TEST_F(PriorityAdmissionTest, high_priority_yields_only_to_active_normal_demand)
{
    publish(VNPU_PRIORITY_NORMAL, normal_window_, 0);
    EXPECT_TRUE(priority_admission_allowed(&sched_, VNPU_PRIORITY_HIGH, normal_window_));
    publish(VNPU_PRIORITY_NORMAL, normal_window_, normal_window_);
    EXPECT_FALSE(priority_admission_allowed(&sched_, VNPU_PRIORITY_HIGH, normal_window_));
    publish(VNPU_PRIORITY_NORMAL, high_window_, high_window_);
    EXPECT_TRUE(priority_admission_allowed(&sched_, VNPU_PRIORITY_HIGH, high_window_));
}

TEST_F(PriorityAdmissionTest, waiting_normal_is_released_when_high_priority_exits)
{
    publish(VNPU_PRIORITY_HIGH, high_window_, high_window_);
    EXPECT_FALSE(priority_admission_allowed(&sched_, VNPU_PRIORITY_NORMAL, high_window_));
    uint64_t after_exit = high_window_ + VNPU_TIMEOUT_PERIOD + 1;
    EXPECT_TRUE(priority_admission_allowed(&sched_, VNPU_PRIORITY_NORMAL, after_exit));
}

TEST_F(PriorityAdmissionTest, waiting_normal_is_released_when_high_priority_stops_submitting)
{
    publish(VNPU_PRIORITY_HIGH, high_window_, high_window_);
    EXPECT_FALSE(priority_admission_allowed(&sched_, VNPU_PRIORITY_NORMAL, high_window_));
    uint64_t after_idle = high_window_ + VNPU_NO_TASK_TIMEOUT_PERIOD + 1;
    publish(VNPU_PRIORITY_HIGH, after_idle, high_window_);
    EXPECT_TRUE(priority_admission_allowed(&sched_, VNPU_PRIORITY_NORMAL, after_idle));
}

TEST_F(PriorityAdmissionTest, activity_expiry_boundary_and_concurrent_timestamp)
{
    publish(VNPU_PRIORITY_HIGH, high_window_, high_window_ - VNPU_NO_TASK_TIMEOUT_PERIOD);
    EXPECT_FALSE(priority_admission_allowed(&sched_, VNPU_PRIORITY_NORMAL, high_window_));
    publish(VNPU_PRIORITY_HIGH, high_window_, high_window_ - VNPU_NO_TASK_TIMEOUT_PERIOD - 1);
    EXPECT_TRUE(priority_admission_allowed(&sched_, VNPU_PRIORITY_NORMAL, high_window_));
    publish(VNPU_PRIORITY_HIGH, high_window_ + 1, high_window_ + 1);
    EXPECT_FALSE(priority_admission_allowed(&sched_, VNPU_PRIORITY_NORMAL, high_window_));
}

TEST_F(PriorityAdmissionTest, null_context_allows_submission)
{
    EXPECT_TRUE(priority_admission_allowed(nullptr, VNPU_PRIORITY_NORMAL, high_window_));
    EXPECT_TRUE(priority_admission_allowed(nullptr, VNPU_PRIORITY_HIGH, normal_window_));
}

// check_timeout returns true when timestamp is recent (within threshold).
TEST_F(CoreLimiterTest, check_timeout_within_threshold)
{
    atomic_uint_fast64_t ts;
    atomic_store(&ts, ns_now());
    EXPECT_TRUE(check_timeout(&ts, NS_PER_S));
}

// check_timeout returns false when timestamp is older than threshold.
TEST_F(CoreLimiterTest, check_timeout_beyond_threshold)
{
    atomic_uint_fast64_t ts;
    atomic_store(&ts, ns_now() - 2 * NS_PER_S);
    EXPECT_FALSE(check_timeout(&ts, NS_PER_S));
}

// add_stream with multiple distinct pointers inserts all into stream_map.
TEST_F(CoreLimiterTest, add_stream_distinct)
{
    void *s1 = reinterpret_cast<void *>(0x5001);
    void *s2 = reinterpret_cast<void *>(0x5002);
    void *s3 = reinterpret_cast<void *>(0x5003);
    g_cache_streams.num_streams = 0;
    add_stream(s1);
    add_stream(s2);
    add_stream(s3);
    EXPECT_EQ(hashmap_contains(stream_map, s1), 1);
    EXPECT_EQ(hashmap_contains(stream_map, s2), 1);
    EXPECT_EQ(hashmap_contains(stream_map, s3), 1);
}

// remove_stream decrements g_cache_streams.num_streams.
TEST_F(CoreLimiterTest, remove_stream_decrements_cache)
{
    void *stm = reinterpret_cast<void *>(0x5004);
    g_cache_streams.num_streams = 0;
    restore_streams(stm);
    int before = g_cache_streams.num_streams;
    remove_stream(NULL, stm);
    EXPECT_LT(g_cache_streams.num_streams, before);
}

// set_event_record_status on a non-captured stream leaves event.ptr == NULL.
TEST_F(CoreLimiterTest, set_event_record_status_no_capture)
{
    void *stm = reinterpret_cast<void *>(0x5005);
    void *evt = reinterpret_cast<void *>(0x5006);
    g_cache_streams.num_streams = 0;
    add_stream(stm);
    set_event_create_status(evt);
    set_event_record_status(evt, stm);
    void *ptr = nullptr;
    bool cap = true;
    hashmap_get_ptr(event_map, evt, &ptr);
    hashmap_get_capture_status(event_map, evt, &cap);
    EXPECT_EQ(ptr, nullptr);
    EXPECT_FALSE(cap);
}

// set_stream_capture(false) clears capture status on the head stream itself.
TEST_F(CoreLimiterTest, set_stream_capture_false_clears_self)
{
    void *stm = reinterpret_cast<void *>(0x5007);
    g_cache_streams.num_streams = 0;
    restore_streams(stm);
    bool capture = true;
    set_stream_capture(&capture, stm);
    capture = false;
    set_stream_capture(&capture, stm);
    MapValue v;
    hashmap_get(stream_map, stm, &v);
    EXPECT_FALSE(v.capture_status);
}

// slide_window_check returns true for the alive vNPU after init.
TEST_F(CoreLimiterTest, slide_window_check_self_alive)
{
    // slide_window_len is 0 by default (zero-filled shmem); set it so the
    // slide window loop can iterate past the current vNPU.
    g_vnpu_sched_context->slide_window_len.store(1, std::memory_order_relaxed);

    // g_vnpu_id is kept alive by the alive-flush thread (period: ~1ms).
    // Retry to handle the race.
    bool alive = false;
    for (int i = 0; i < 100 && !alive; ++i) {
        alive = slide_window_check(g_vnpu_id);
        if (!alive) {
            usleep(100);
        }
    }
    EXPECT_TRUE(alive);
}

// check_and_borrow_timeslice for the alive vNPU does not crash.
TEST_F(CoreLimiterTest, check_and_borrow_timeslice_self)
{
    check_and_borrow_timeslice(g_vnpu_id);
    SUCCEED();
}

// check_and_borrow_timeslice for a dead vNPU is a safe no-op.
TEST_F(CoreLimiterTest, check_and_borrow_timeslice_dead)
{
    int dead = (g_vnpu_id + 1) % MAX_VNPU;
    check_and_borrow_timeslice(dead);
    SUCCEED();
}

// ---- launch stats dispatch pipeline (block_dim statistics feeding vnpu_stats) ----

// stream_is_capturing: NULL stream, unknown stream and captured stream.
TEST_F(CoreLimiterTest, stream_is_capturing_guards)
{
    EXPECT_FALSE(stream_is_capturing(NULL));

    rtStream_t stm = reinterpret_cast<rtStream_t>(0x6001);
    EXPECT_FALSE(stream_is_capturing(stm)); // not registered -> lookup miss

    g_cache_streams.num_streams = 0;
    add_stream(stm);
    bool capture = true;
    set_stream_capture(&capture, stm);
    EXPECT_TRUE(stream_is_capturing(stm));

    (void)hashmap_remove(stream_map, stm); // cleanup for later cases
}

// capture stats accumulate per stream and transfer to the model on demand.
TEST_F(CoreLimiterTest, capture_stats_accumulate_and_transfer)
{
    rtStream_t stm = reinterpret_cast<rtStream_t>(0x6002);
    rtModel_t mdl = reinterpret_cast<rtModel_t>(0x6003);

    EXPECT_EQ(capture_stats_transfer_to_model(stm, NULL), -1); // null model guard
    EXPECT_EQ(capture_stats_transfer_to_model(stm, mdl), -1);  // no stats entry yet

    capture_stats_add(stm, 10);
    capture_stats_add(stm, 6);
    capture_stats_add(NULL, 5); // null stream guard

    EXPECT_EQ(model_stats_get(NULL, NULL, NULL), -1); // null model guard
    EXPECT_EQ(model_stats_get(mdl, NULL, NULL), -1);  // no model entry yet

    ASSERT_EQ(capture_stats_transfer_to_model(stm, mdl), 0);
    uint64_t blockDim = 0;
    uint64_t count = 0;
    ASSERT_EQ(model_stats_get(mdl, &blockDim, &count), 0);
    EXPECT_EQ(blockDim, 16U);
    EXPECT_EQ(count, 2U);
}

// Task-group intervals attribute launches to the group handle; a task update
// refreshes the group value from the update interval accumulation.
TEST_F(CoreLimiterTest, task_grp_and_update_flow)
{
    rtStream_t stm = reinterpret_cast<rtStream_t>(0x6004);
    rtStream_t updStm = reinterpret_cast<rtStream_t>(0x6005);
    rtModel_t mdl = reinterpret_cast<rtModel_t>(0x6006);
    rtTaskGrp_t grp = reinterpret_cast<rtTaskGrp_t>(0x7001);
    rtTaskGrp_t updGrp = reinterpret_cast<rtTaskGrp_t>(0x7002);

    // End without begin: state guards are silent no-ops.
    task_grp_end(stm, grp);
    task_update_end(updStm);

    // Group interval: two launches of blockDim 8 are attributed to grp (16).
    task_grp_begin(stm);
    launch_stats_dispatch(stm, 8);
    launch_stats_dispatch(stm, 8);
    task_grp_end(stm, grp);

    // Update interval: three launches of blockDim 5 refresh updGrp (15).
    task_update_begin(updStm, updGrp);
    launch_stats_dispatch(updStm, 5);
    launch_stats_dispatch(updStm, 5);
    launch_stats_dispatch(updStm, 5);
    task_update_end(updStm);

    // The model receives the group's block_dim and the launch count.
    ASSERT_EQ(capture_stats_transfer_to_model(stm, mdl), 0);
    uint64_t blockDim = 0;
    uint64_t count = 0;
    ASSERT_EQ(model_stats_get(mdl, &blockDim, &count), 0);
    EXPECT_EQ(blockDim, 16U); // stream buffer 0 + group 16
    EXPECT_EQ(count, 2U);
}

// A plain (non-capturing, non-grouped) launch goes straight to vnpu_stats_record.
TEST_F(CoreLimiterTest, launch_stats_dispatch_plain_kernel_records_vnpu_stats)
{
    uint8_t id = get_vnpu_id();
    vnpu_stats_aggregate_t before;
    vnpu_stats_aggregate_t after;
    ASSERT_EQ(vnpu_stats_query(id, &before), ENPU_SUCCESS);

    launch_stats_dispatch(reinterpret_cast<rtStream_t>(0x6007), 32);

    ASSERT_EQ(vnpu_stats_query(id, &after), ENPU_SUCCESS);
    EXPECT_EQ(after.sum_block_dim - before.sum_block_dim, 32U);
    EXPECT_EQ(after.launch_count - before.launch_count, 1U);
}

// A capturing stream buffers launches into capture stats instead of recording
// them into the vnpu stats buckets.
TEST_F(CoreLimiterTest, launch_stats_dispatch_capturing_stream_buffers)
{
    rtStream_t stm = reinterpret_cast<rtStream_t>(0x6008);
    rtModel_t mdl = reinterpret_cast<rtModel_t>(0x6009);

    g_cache_streams.num_streams = 0;
    restore_streams(stm);
    bool capture = true;
    set_stream_capture(&capture, stm);

    uint8_t id = get_vnpu_id();
    vnpu_stats_aggregate_t before;
    vnpu_stats_aggregate_t after;
    ASSERT_EQ(vnpu_stats_query(id, &before), ENPU_SUCCESS);
    launch_stats_dispatch(stm, 7);
    ASSERT_EQ(vnpu_stats_query(id, &after), ENPU_SUCCESS);
    EXPECT_EQ(after.sum_block_dim, before.sum_block_dim); // not recorded directly
    EXPECT_EQ(after.launch_count, before.launch_count);

    // The launch landed in the stream's capture buffer instead.
    ASSERT_EQ(capture_stats_transfer_to_model(stm, mdl), 0);
    uint64_t blockDim = 0;
    uint64_t count = 0;
    ASSERT_EQ(model_stats_get(mdl, &blockDim, &count), 0);
    EXPECT_EQ(blockDim, 7U);
    EXPECT_EQ(count, 1U);

    (void)hashmap_remove(stream_map, stm); // cleanup
}
