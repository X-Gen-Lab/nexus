/**
 * \file            hosted_test.cpp
 * \brief           Hosted scheduler ownership and SMP lifetime boundaries
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_memory_utils.h"
#include "nexus/arch/arch.h"
#include "nexus/os/esp_idf.h"
#include "nexus/os/freertos.h"
#include "nexus/os/storage.h"
#include "nexus/platform/hosted.h"
#include <gtest/gtest.h>
#include <thread>

namespace {
struct Kernel {
    int pinned = -1;
    nx_channel_t* closing = nullptr;
    int state = taskSCHEDULER_RUNNING;
    eTaskState child = eRunning;
    unsigned deleted = 0;
    unsigned reclaimed = 0;
    unsigned locks = 0;
    unsigned starts = 0;
    bool isr = false;
    bool reject_mutex = false;
    const void* outside = nullptr;
    nx_time_us_t now = 0;
};
Kernel kernel;
class Hosted : public testing::Test {
  protected:
    void SetUp() override {
        kernel = {};
    }
};
void entry(void*) {
    ++kernel.starts;
}
} /* namespace */

extern "C" {
int xPortGetCoreID() {
    return 1;
}
TaskHandle_t xTaskCreateStaticPinnedToCore(void (*fn)(void*), const char* name,
                                           uint32_t depth, void* arg,
                                           unsigned priority,
                                           StackType_t* stack,
                                           StaticTask_t* tcb, int core) {
    kernel.pinned = core;
    return xTaskCreateStatic(fn, name, depth, arg, priority, stack, tcb);
}
uint32_t ulTaskNotifyTakeIndexed(unsigned, int, TickType_t ticks) {
    vTaskDelay(ticks);
    return 0;
}
int xTaskNotifyIndexed(TaskHandle_t, unsigned, uint32_t, eNotifyAction) {
    EXPECT_FALSE(kernel.isr);
    return pdTRUE;
}
int xTaskNotifyIndexedFromISR(TaskHandle_t, unsigned, uint32_t, eNotifyAction,
                              int*) {
    EXPECT_TRUE(kernel.isr);
    return pdTRUE;
}
bool esp_ptr_in_dram(const void* addr) {
    return addr != kernel.outside;
}
bool nx_arch_is_privileged() {
    return true;
}
bool nx_arch_in_isr() {
    return kernel.isr;
}
bool nx_arch_irq_is_masked() {
    return false;
}
nx_arch_irq_masks_t nx_arch_irq_masks() {
    return {};
}
nx_time_us_t nx_time_now_us() {
    return kernel.now;
}
int xTaskGetSchedulerState() {
    return kernel.state;
}
TaskHandle_t xTaskGetCurrentTaskHandle() {
    static StaticTask_t self;
    return &self;
}
void vTaskStartScheduler() {
    FAIL();
}
void nx_freertos_assert_failed(const char*, unsigned) {
    std::abort();
}
void vTaskSuspendAll() {
    FAIL() << "suspending one CPU cannot exclude its peer";
}
int xTaskResumeAll() {
    return pdTRUE;
}
void vTaskSuspend(TaskHandle_t) {
    FAIL();
}
void vTaskDelete(TaskHandle_t) {
    ++kernel.deleted;
}
void vTaskDelay(TickType_t ticks) {
    kernel.now += ticks * 10000U;
}
eTaskState eTaskGetState(TaskHandle_t) {
    return kernel.child;
}
TaskHandle_t xTaskCreateStatic(void (*)(void*), const char*, uint32_t depth,
                               void*, unsigned, StackType_t*,
                               StaticTask_t* tcb) {
    tcb->depth = depth;
    return tcb;
}
QueueHandle_t xQueueCreateStatic(unsigned, unsigned, void*, StaticQueue_t* q) {
    q->count = 0;
    return q;
}
void vQueueDelete(QueueHandle_t) {
    ++kernel.reclaimed;
}
unsigned uxQueueMessagesWaiting(QueueHandle_t q) {
    return q->count;
}
int xQueueSend(QueueHandle_t q, const void*, TickType_t) {
    EXPECT_EQ(kernel.locks, 1U);
    ++q->count;
    return pdTRUE;
}
int xQueueReceive(QueueHandle_t q, void*, TickType_t) {
    EXPECT_EQ(kernel.locks, 1U);
    if (!q->count)
        return pdFALSE;
    --q->count;
    return pdTRUE;
}
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t* sem) {
    sem->count = 0;
    return sem;
}
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* sem) {
    if (kernel.reject_mutex)
        return nullptr;
    sem->count = 2;
    return sem;
}
int xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks) {
    if (kernel.closing && ticks && sem->count == 0) {
        auto* channel = kernel.closing;
        kernel.closing = nullptr;
        EXPECT_EQ(kernel.locks, 0U);
        EXPECT_EQ(nx_channel_close(channel), NX_SUCCESS);
    }
    if (sem->count == 0 || sem->count == 3) {
        vTaskDelay(ticks);
        return pdFALSE;
    }
    if (sem->count == 2) {
        ++kernel.locks;
        sem->count = 3;
    } else {
        sem->count = 0;
    }
    return pdTRUE;
}
int xSemaphoreGive(SemaphoreHandle_t sem) {
    if (sem->count == 3) {
        --kernel.locks;
        sem->count = 2;
    } else {
        sem->count = 1;
    }
    return pdTRUE;
}
int xSemaphoreGiveFromISR(SemaphoreHandle_t sem, int*) {
    return xSemaphoreGive(sem);
}
}

TEST_F(Hosted, RejectsBootstrapAndPausedScheduler) {
    nx_notify_t notify{};
    kernel.state = taskSCHEDULER_SUSPENDED;
    EXPECT_EQ(nx_notify_init(&notify), NX_ERROR_CONTEXT);
    kernel.state = taskSCHEDULER_NOT_STARTED;
    EXPECT_EQ(nx_notify_init(&notify), NX_ERROR_CONTEXT);
    EXPECT_EQ(nx_task_discard_before_scheduler(nullptr), NX_ERROR_CONTEXT);
    EXPECT_EQ(kernel.starts, 0U);
}
TEST_F(Hosted, CannotOwnIdfScheduler) {
    EXPECT_EQ(nx_os_run(entry, nullptr), NX_ERROR_CONTEXT);
    EXPECT_EQ(kernel.starts, 0U);
    kernel.state = taskSCHEDULER_NOT_STARTED;
    EXPECT_EQ(nx_os_run(entry, nullptr), NX_ERROR_CONTEXT);
    EXPECT_EQ(kernel.starts, 0U);
}
TEST_F(Hosted, JoinRetainsStorageAcrossCrossCoreDeleteRace) {
    nx_task_t task{};
    NX_OS_STACK_DEFINE(stack, 4096);
    ASSERT_EQ(
        nx_task_start(&task, "worker", stack, sizeof(stack), 2, entry, nullptr),
        NX_SUCCESS);
    EXPECT_EQ(task.control.depth, sizeof(stack));
    ASSERT_EQ(xSemaphoreGive(task.finished), pdTRUE);
    EXPECT_EQ(nx_task_join_until(&task, 1), NX_ERROR_TIMEOUT);
    EXPECT_EQ(kernel.deleted, 0U);
    EXPECT_EQ(kernel.reclaimed, 0U);
    kernel.child = eSuspended;
    EXPECT_EQ(nx_task_join_until(&task, 0), NX_SUCCESS);
    EXPECT_EQ(kernel.deleted, 1U);
    EXPECT_EQ(kernel.reclaimed, 1U);
}
TEST_F(Hosted, RejectsShortAndExternalStorage) {
    NX_OS_STACK_DEFINE(stack, 4096);
    static nx_task_t task{};
    EXPECT_EQ(nx_task_start(&task, "worker", stack, 128, 2, entry, nullptr),
              NX_ERROR_INVALID);
    nx_permanent_task_t worker{};
    kernel.outside = stack + sizeof(stack) - 1;
    EXPECT_EQ(nx_permanent_task_start(&worker, "worker", stack, sizeof(stack),
                                      2, entry, nullptr),
              NX_ERROR_INVALID);
    kernel.outside = &task;
    EXPECT_EQ(
        nx_task_start(&task, "worker", stack, sizeof(stack), 2, entry, nullptr),
        NX_ERROR_INVALID);
    kernel.outside = nullptr;
}
TEST_F(Hosted, MutexCreationFailureUnwindsQueue) {
    nx_channel_t channel{};
    unsigned data{};
    kernel.reject_mutex = true;
    EXPECT_EQ(
        nx_channel_init(&channel, &data, sizeof(data), 1, sizeof(data), 1),
        NX_ERROR_IO);
    EXPECT_EQ(channel.queue.handle, nullptr);
    EXPECT_EQ(kernel.reclaimed, 1U);
}
TEST_F(Hosted, ChannelCloseSerializesAndDrains) {
    nx_channel_t channel{};
    unsigned data{}, item{};
    nx_channel_waiter_t waiter{};
    ASSERT_EQ(
        nx_channel_init(&channel, &data, sizeof(data), 1, sizeof(data), 1),
        NX_SUCCESS);
    ASSERT_EQ(nx_channel_waiter_init(&waiter), NX_SUCCESS);
    EXPECT_EQ(nx_channel_send_until(&channel, &item, 0, &waiter), NX_SUCCESS);
    EXPECT_EQ(nx_channel_close(&channel), NX_SUCCESS);
    EXPECT_EQ(nx_channel_destroy(&channel), NX_ERROR_BUSY);
    EXPECT_EQ(nx_channel_send_until(&channel, &item, 0, &waiter),
              NX_ERROR_CANCELLED);
    EXPECT_EQ(nx_channel_receive_until(&channel, &item, 0, &waiter),
              NX_SUCCESS);
    EXPECT_EQ(nx_channel_destroy(&channel), NX_SUCCESS);
    EXPECT_EQ(nx_channel_waiter_destroy(&waiter), NX_SUCCESS);
    EXPECT_EQ(kernel.locks, 0U);
    EXPECT_EQ(kernel.reclaimed, 3U);
}
TEST_F(Hosted, KernelCallableIsrUsesOnlyIsrWake) {
    nx_notify_t notify{};
    ASSERT_EQ(nx_notify_init(&notify), NX_SUCCESS);
    kernel.isr = true;
    EXPECT_EQ(nx_notify_wake(&notify), NX_ERROR_CONTEXT);
    EXPECT_EQ(nx_notify_wake_from_isr(&notify), NX_SUCCESS);
    EXPECT_EQ(notify.sequence, 1U);
    kernel.isr = false;
    EXPECT_EQ(nx_notify_destroy(&notify), NX_SUCCESS);
}

TEST_F(Hosted, IsrCannotPublishBeforeIdfStarts) {
    nx_notify_t notify{};
    ASSERT_EQ(nx_notify_init(&notify), NX_SUCCESS);
    kernel.isr = true;
    kernel.state = taskSCHEDULER_NOT_STARTED;
    EXPECT_EQ(nx_notify_wake_from_isr(&notify), NX_ERROR_CONTEXT);
    EXPECT_EQ(notify.sequence, 0U);
    kernel.state = taskSCHEDULER_SUSPENDED;
    EXPECT_EQ(nx_notify_wake_from_isr(&notify), NX_SUCCESS);
    EXPECT_EQ(notify.sequence, 1U);
}

TEST_F(Hosted, BusyMutexHonorsTryAndLeavesWaiterReusable) {
    nx_channel_t channel{};
    unsigned data{}, item{};
    nx_channel_waiter_t waiter{};
    ASSERT_EQ(
        nx_channel_init(&channel, &data, sizeof(data), 1, sizeof(data), 1),
        NX_SUCCESS);
    ASSERT_EQ(nx_channel_waiter_init(&waiter), NX_SUCCESS);
    ASSERT_EQ(xSemaphoreTake(channel.guard, 0), pdTRUE);
    EXPECT_EQ(nx_channel_send_until(&channel, &item, 0, &waiter),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(kernel.now, 0U);
    EXPECT_EQ(waiter.active, 0U);
    EXPECT_EQ(xSemaphoreGive(channel.guard), pdTRUE);
    EXPECT_EQ(nx_channel_receive_until(&channel, &item, 1, &waiter),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(channel.receive_waiters, nullptr);
    EXPECT_EQ(channel.queue.users, 0U);
    EXPECT_EQ(nx_channel_close(&channel), NX_SUCCESS);
    EXPECT_EQ(nx_channel_destroy(&channel), NX_SUCCESS);
    EXPECT_EQ(nx_channel_waiter_destroy(&waiter), NX_SUCCESS);
}

TEST_F(Hosted, DirectNotificationRejectsExternalControlBeforeBinding) {
    static nx_freertos_direct_notify_t slot{};
    auto receiver = xTaskGetCurrentTaskHandle();
    kernel.outside = &slot;
    EXPECT_EQ(nx_freertos_direct_notify_init(&slot, receiver, 0),
              NX_ERROR_INVALID);
    EXPECT_EQ(slot.receiver, nullptr);
    EXPECT_EQ(nx_freertos_direct_notify_port(&slot).context, nullptr);
    kernel.outside = nullptr;
    ASSERT_EQ(nx_freertos_direct_notify_init(&slot, receiver, 0), NX_SUCCESS);
    auto port = nx_freertos_direct_notify_port(&slot);
    uint32_t sequence = port.arm(port.context);
    kernel.isr = true;
    EXPECT_EQ(port.wake(port.context), NX_SUCCESS);
    kernel.isr = false;
    EXPECT_EQ(port.wait(port.context, sequence, 1), NX_SUCCESS);
    EXPECT_EQ(nx_freertos_direct_notify_destroy(&slot), NX_SUCCESS);
}

namespace {
struct Device {
    nx_hosted_t host{};
    nx_lifecycle_plan_t plan{};
    bool fail = true;
    unsigned releases = 0;
};
nx_result_t admit(void*, const void*) {
    return NX_SUCCESS;
}
nx_lifecycle_acquisition_t attach_device(void* context, const void*) {
    auto* device = static_cast<Device*>(context);
    nx_lifecycle_state_t snapshot{};
    EXPECT_EQ(nx_hosted_snapshot(&device->host, &snapshot), NX_ERROR_BUSY);
    EXPECT_EQ(nx_hosted_attach(&device->host, &device->plan), NX_ERROR_BUSY);
    std::thread peer([device]() {
        nx_lifecycle_state_t copy{};
        EXPECT_EQ(nx_hosted_attach(&device->host, &device->plan),
                  NX_ERROR_BUSY);
        EXPECT_EQ(nx_hosted_detach(&device->host, &device->plan),
                  NX_ERROR_BUSY);
        EXPECT_EQ(nx_hosted_snapshot(&device->host, &copy), NX_ERROR_BUSY);
    });
    peer.join();
    return {device->fail ? NX_ERROR_IO : NX_SUCCESS, true};
}
nx_result_t release_device(void* context, const void*) {
    auto* device = static_cast<Device*>(context);
    ++device->releases;
    return device->fail ? NX_ERROR_TIMEOUT : NX_SUCCESS;
}
} /* namespace */

TEST_F(Hosted, RollbackFailurePreservesPlanAndBothErrorsUntilDetachRetry) {
    const nx_lifecycle_ops_t ops = {admit, attach_device, release_device};
    Device device{};
    const nx_lifecycle_entry_t resource{&ops, &device, nullptr};
    device.plan = {&resource, 1, nx_idf_hosted_check, nullptr};
    auto* host = &device.host;
    kernel.isr = true;
    EXPECT_EQ(nx_hosted_attach(host, &device.plan), NX_ERROR_CONTEXT);
    kernel.isr = false;
    EXPECT_EQ(nx_hosted_attach(host, &device.plan), NX_ERROR_IO);
    nx_lifecycle_state_t snapshot{};
    ASSERT_EQ(nx_hosted_snapshot(host, &snapshot), NX_SUCCESS);
    EXPECT_EQ(snapshot.phase, NX_LIFECYCLE_DRAINING);
    EXPECT_EQ(snapshot.primary, NX_ERROR_IO);
    EXPECT_EQ(snapshot.cleanup, NX_ERROR_TIMEOUT);
    EXPECT_EQ(snapshot.cursor, 1U);
    auto copy = device.plan;
    EXPECT_EQ(nx_hosted_detach(host, &copy), NX_ERROR_STATE);
    EXPECT_EQ(nx_hosted_attach(host, &device.plan), NX_ERROR_STATE);
    device.fail = false;
    EXPECT_EQ(nx_hosted_detach(host, &device.plan), NX_SUCCESS);
    ASSERT_EQ(nx_hosted_snapshot(host, &snapshot), NX_SUCCESS);
    EXPECT_EQ(snapshot.phase, NX_LIFECYCLE_IDLE);
    EXPECT_EQ(snapshot.primary, NX_ERROR_IO);
    EXPECT_EQ(snapshot.cleanup, NX_SUCCESS);
    EXPECT_EQ(device.releases, 2U);
    EXPECT_EQ(nx_hosted_attach(host, &device.plan), NX_SUCCESS);
    EXPECT_EQ(nx_hosted_attach(host, &device.plan), NX_ERROR_STATE);
    EXPECT_EQ(nx_hosted_detach(host, &device.plan), NX_SUCCESS);
    EXPECT_EQ(device.releases, 3U);
}

TEST_F(Hosted, AffinityRejectsAbsentCoresAndBindsAtCreation) {
    NX_OS_STACK_DEFINE(stack, 4096);
    nx_task_t task{};
    nx_permanent_task_t permanent{};
    EXPECT_EQ(nx_idf_task_start_pinned(&task, "worker", stack, sizeof(stack), 2,
                                       entry, nullptr, 2),
              NX_ERROR_INVALID);
    EXPECT_EQ(task.finished, nullptr);
    EXPECT_EQ(nx_idf_permanent_task_start_pinned(&permanent, "worker", stack,
                                                 sizeof(stack), 2, entry,
                                                 nullptr, UINT32_MAX),
              NX_ERROR_INVALID);
    ASSERT_EQ(nx_idf_task_start_pinned(&task, "worker", stack, sizeof(stack), 2,
                                       entry, nullptr, 1),
              NX_SUCCESS);
    EXPECT_EQ(kernel.pinned, 1);
    ASSERT_EQ(xSemaphoreGive(task.finished), pdTRUE);
    kernel.child = eSuspended;
    EXPECT_EQ(nx_task_join_until(&task, 0), NX_SUCCESS);
    ASSERT_EQ(nx_idf_permanent_task_start_pinned(&permanent, "worker", stack,
                                                 sizeof(stack), 2, entry,
                                                 nullptr, 0),
              NX_SUCCESS);
    EXPECT_EQ(kernel.pinned, 0);
}

TEST_F(Hosted, DiagnosticsReportKernelStateAndIsrWithoutStartingAnything) {
    kernel.state = taskSCHEDULER_SUSPENDED;
    kernel.isr = true;
    auto context = nx_idf_context();
    EXPECT_TRUE(context.isr);
    EXPECT_FALSE(context.masked);
    EXPECT_TRUE(context.scheduler_started);
    EXPECT_TRUE(context.scheduler_suspended);
    EXPECT_EQ(context.core, 1U);
    EXPECT_EQ(context.cores, 2U);
    EXPECT_EQ(kernel.starts, 0U);
}

TEST_F(Hosted, CloseBetweenRegisterAndSleepReturnsBorrowedWaiter) {
    static nx_channel_t channel{};
    unsigned data{}, item{};
    nx_channel_waiter_t waiter{};
    ASSERT_EQ(
        nx_channel_init(&channel, &data, sizeof(data), 1, sizeof(data), 1),
        NX_SUCCESS);
    ASSERT_EQ(nx_channel_waiter_init(&waiter), NX_SUCCESS);
    kernel.closing = &channel;
    EXPECT_EQ(nx_channel_receive_until(&channel, &item, 100, &waiter),
              NX_ERROR_CANCELLED);
    EXPECT_EQ(kernel.now, 0U);
    EXPECT_EQ(channel.receive_waiters, nullptr);
    EXPECT_EQ(nx_channel_destroy(&channel), NX_SUCCESS);
    EXPECT_EQ(nx_channel_waiter_destroy(&waiter), NX_SUCCESS);
}
