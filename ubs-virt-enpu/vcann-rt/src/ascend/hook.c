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

#include "runtime_hook.h"

rt_entry_t rt_library_entry[] = {
    /* aclrt及对应rt接口，cann-9.2.0，共73个 */
    {.name = "rtSetDevice"}, // runtime标识待废弃
    {.name = "aclrtSetDeviceImpl"},
    {.name = "rtSetDeviceWithoutTsd"}, // runtime仓间接口
    {.name = "aclrtSetDeviceWithoutTsdVXXImpl"},
    {.name = "rtGetSocVersion"}, // 仅内部调用, 不拦截, runtime标识待废弃
    {.name = "rtMalloc"},        // runtime标识待废弃
    {.name = "aclrtMallocImpl"},
    {.name = "aclrtMallocAlign32Impl"},
    {.name = "rtMallocCached"}, // runtime标识待废弃
    {.name = "aclrtMallocCachedImpl"},
    {.name = "rtMemAllocManaged"}, // runtime标识待废弃
    {.name = "aclrtMemAllocManagedImpl"},
    {.name = "rtMallocPhysical"}, // runtime仓间接口
    {.name = "rtFreePhysical"},   // mem-swap 扩展符号
    {.name = "aclrtMallocPhysicalImpl"},
    {.name = "aclrtFreePhysicalImpl"},
    {.name = "rtMemGetInfoEx"},                     // runtime标识待废弃
    {.name = "rtMallocHost"},                       // mem-swap 扩展符号
    {.name = "rtFreeHost"},                         // mem-swap 扩展符号
    {.name = "rtReserveMemAddress"},                // mem-swap 扩展符号
    {.name = "rtReleaseMemAddress"},                // mem-swap 扩展符号
    {.name = "rtMapMem"},                           // mem-swap 扩展符号
    {.name = "aclrtMapMemImpl"},                    // mem-swap 扩展符号
    {.name = "rtUnmapMem"},                         // mem-swap 扩展符号
    {.name = "aclrtUnmapMemImpl"},                  // mem-swap 扩展符号
    {.name = "rtMemcpy"},                           // mem-swap 扩展符号
    {.name = "aclrtMemcpyImpl"},                    // mem-swap 扩展符号
    {.name = "rtsPointerGetAttributes"},            // mem-swap 扩展符号
    {.name = "rtPointerGetAttributes"},             // mem-swap 扩展符号
    {.name = "aclrtPointerGetAttributesImpl"},      // mem-swap 扩展符号
    {.name = "rtMemcpyAsync"},                      // mem-swap 扩展符号
    {.name = "aclrtMemcpyAsyncImpl"},               // mem-swap 扩展符号
    {.name = "rtMemGetAllocationGranularity"},      // mem-swap 扩展符号
    {.name = "rtFree"},                             // mem-swap 扩展符号
    {.name = "aclrtFreeImpl"},                      // mem-swap 扩展符号
    {.name = "rtsCheckMemType"},                    // mem-swap 扩展符号
    {.name = "aclrtCheckMemTypeImpl"},              // mem-swap 扩展符号
    {.name = "rtMemcpyAsyncEx"},                    // mem-swap 扩展符号
    {.name = "aclrtMemcpyAsyncWithConditionImpl"},  // mem-swap 扩展符号
    {.name = "rtsMemcpyBatch"},                     // mem-swap 扩展符号
    {.name = "aclrtMemcpyBatchImpl"},               // mem-swap 扩展符号
    {.name = "aclrtMemcpyBatchV2Impl"},             // mem-swap 扩展符号
    {.name = "rtsMemcpyBatchAsync"},                // mem-swap 扩展符号
    {.name = "aclrtMemcpyBatchAsyncImpl"},          // mem-swap 扩展符号
    {.name = "aclrtMemcpyBatchAsyncV2Impl"},        // mem-swap 扩展符号
    {.name = "rtMemcpy2d"},                         // mem-swap 扩展符号
    {.name = "aclrtMemcpy2dImpl"},                  // mem-swap 扩展符号
    {.name = "rtMemcpy2dAsync"},                    // mem-swap 扩展符号
    {.name = "aclrtMemcpy2dAsyncImpl"},             // mem-swap 扩展符号
    {.name = "rtsSetMemcpyDesc"},                   // mem-swap 扩展符号
    {.name = "aclrtSetMemcpyDescImpl"},             // mem-swap 扩展符号
    {.name = "rtsMemcpyAsyncWithDesc"},             // mem-swap 扩展符号
    {.name = "aclrtMemcpyAsyncWithDescImpl"},       // mem-swap 扩展符号
    {.name = "rtMemcpyAsyncWithOffset"},            // mem-swap 扩展符号
    {.name = "aclrtMemcpyAsyncWithOffsetImpl"},     // mem-swap 扩展符号
    {.name = "rtMemset"},                           // mem-swap 扩展符号
    {.name = "aclrtMemsetImpl"},                    // mem-swap 扩展符号
    {.name = "rtMemsetAsync"},                      // mem-swap 扩展符号
    {.name = "aclrtMemsetAsyncImpl"},               // mem-swap 扩展符号
    {.name = "rtMemsetD32"},                        // mem-swap 扩展符号
    {.name = "aclrtMemsetD32Impl"},                 // mem-swap 扩展符号
    {.name = "rtMemsetD32Async"},                   // mem-swap 扩展符号
    {.name = "aclrtMemsetD32AsyncImpl"},            // mem-swap 扩展符号
    {.name = "rtMemPrefetchToDevice"},              // mem-swap 扩展符号
    {.name = "aclrtMemP2PMapImpl"},                 // mem-swap 扩展符号
    {.name = "rtsIpcMemGetExportKey"},              // mem-swap 扩展符号
    {.name = "aclrtIpcMemGetExportKeyImpl"},        // mem-swap 扩展符号
    {.name = "rtsIpcMemImportByKey"},               // mem-swap 扩展符号
    {.name = "aclrtIpcMemImportByKeyImpl"},         // mem-swap 扩展符号
    {.name = "rtsValueWrite"},                      // mem-swap 扩展符号
    {.name = "aclrtValueWriteImpl"},                // mem-swap 扩展符号
    {.name = "rtsValueWait"},                       // mem-swap 扩展符号
    {.name = "aclrtValueWaitImpl"},                 // mem-swap 扩展符号
    {.name = "rtMemSetAccess"},                     // mem-swap 扩展符号
    {.name = "aclrtMemSetAccessImpl"},              // mem-swap 扩展符号
    {.name = "rtMemGetAccess"},                     // mem-swap 扩展符号
    {.name = "aclrtMemGetAccessImpl"},              // mem-swap 扩展符号
    {.name = "rtMemRetainAllocationHandle"},        // mem-swap 扩展符号
    {.name = "aclrtMemRetainAllocationHandleImpl"}, // mem-swap 扩展符号
    {.name = "rtMemGetAddressRange"},               // mem-swap 扩展符号
    {.name = "aclrtMemGetAddressRangeImpl"},        // mem-swap 扩展符号
    {.name = "rtMemMapSelectedLink"},               // mem-swap 扩展符号
    {.name = "aclrtMemMapSelectedLinkImpl"},        // mem-swap 扩展符号
    {.name = "rtCmoAsync"},                         // mem-swap 扩展符号
    {.name = "rtsCmoAsync"},                        // mem-swap 扩展符号
    {.name = "aclrtCmoAsyncImpl"},                  // mem-swap 扩展符号
    {.name = "rtsCmoAsyncWithBarrier"},             // mem-swap 扩展符号
    {.name = "aclrtCmoAsyncWithBarrierImpl"},       // mem-swap 扩展符号
    {.name = "rtsLaunchCmoAddrTask"},               // mem-swap 扩展符号
    {.name = "aclrtCmoAsyncWithDescImpl"},          // mem-swap 扩展符号
    {.name = "aclrtGetMemInfoImpl"},

    {.name = "rtLaunchKernelByFuncHandleV3"}, // runtime标识待废弃
    {.name = "aclrtLaunchKernelImpl"},
    {.name = "rtsLaunchKernelWithHostArgs"}, // runtime标识待废弃
    {.name = "aclrtLaunchKernelWithHostArgsImpl"},
    {.name = "rtsLaunchKernelWithConfig"}, // runtime标识待废弃
    {.name = "aclrtLaunchKernelWithConfigImpl"},
    {.name = "rtsLaunchKernelWithDevArgs"}, // runtime标识待废弃
    {.name = "aclrtLaunchKernelV2Impl"},
    {.name = "rtsLaunchRandomNumTask"}, // runtime标识待废弃
    {.name = "aclrtRandomNumAsyncImpl"},
    {.name = "rtsLaunchReduceAsyncTask"}, // runtime标识待废弃
    {.name = "aclrtReduceAsyncImpl"},
    {.name = "rtsLaunchUpdateTask"}, // runtime标识待废弃
    {.name = "aclrtTaskUpdateAsyncImpl"},
    {.name = "rtLaunchKernelWithArgsArray"},            // cann-9.2.0新增
    {.name = "aclrtLaunchKernelWithArgsArrayImpl"},     // cann-9.2.0新增
    {.name = "rtLaunchSIMTKernelWithHostArgs"},         // cann-9.2.0新增
    {.name = "aclrtLaunchSIMTKernelWithHostArgsImpl"},  // cann-9.2.0新增
    {.name = "rtLaunchSIMTKernelWithArgsArray"},        // cann-9.2.0新增
    {.name = "aclrtLaunchSIMTKernelWithArgsArrayImpl"}, // cann-9.2.0新增
    {.name = "rtModelExecute"},                         // runtime标识待废弃
    {.name = "aclmdlRIExecuteAsyncImpl"},
    {.name = "rtStreamBeginCapture"}, // runtime标识待废弃
    {.name = "aclmdlRICaptureBeginImpl"},
    {.name = "rtStreamEndCapture"}, // runtime标识待废弃
    {.name = "aclmdlRICaptureEndImpl"},
    {.name = "rtsModelExecute"}, // runtime标识待废弃
    {.name = "aclmdlRIExecuteImpl"},
    {.name = "rtsStreamBeginTaskGrp"},
    {.name = "aclmdlRICaptureTaskGrpBeginImpl"},
    {.name = "rtsStreamEndTaskGrp"},
    {.name = "aclmdlRICaptureTaskGrpEndImpl"},
    {.name = "rtsStreamBeginTaskUpdate"},
    {.name = "aclmdlRICaptureTaskUpdateBeginImpl"},
    {.name = "rtsStreamEndTaskUpdate"},
    {.name = "aclmdlRICaptureTaskUpdateEndImpl"},
    {.name = "rtStreamGetCaptureInfo"}, // 仅内部调用, 不拦截
    {.name = "rtModelGetStreams"},      // 仅内部调用, 不拦截
    {.name = "rtStreamGetTasks"},       // 仅内部调用, 不拦截
    {.name = "rtEventCreate"},          // runtime标识待废弃
    {.name = "aclrtCreateEventImpl"},
    {.name = "rtEventCreateWithFlag"}, // runtime标识待废弃
    {.name = "aclrtCreateEventWithFlagImpl"},
    {.name = "rtEventCreateExWithFlag"}, // runtime标识待废弃
    {.name = "aclrtCreateEventExWithFlagImpl"},
    {.name = "rtStreamWaitEvent"}, // runtime标识待废弃
    {.name = "aclrtStreamWaitEventImpl"},
    {.name = "rtEventRecord"}, // runtime标识待废弃
    {.name = "aclrtRecordEventImpl"},
    {.name = "aclrtRecordEventWithFlagImpl"},
    {.name = "rtEventElapsedTime"}, // 仅内部调用, 不拦截
    {.name = "rtEventDestroy"},     // runtime标识待废弃
    {.name = "aclrtDestroyEventImpl"},
    {.name = "rtsNotifyCreate"}, // runtime标识待废弃
    {.name = "aclrtCreateNotifyImpl"},
    {.name = "rtsNotifyWaitAndReset"}, // runtime标识待废弃
    {.name = "aclrtWaitAndResetNotifyImpl"},
    {.name = "rtCntNotifyCreate"},         // runtime标识待废弃
    {.name = "rtCntNotifyCreateWithFlag"}, // runtime标识待废弃
    {.name = "aclrtCntNotifyCreateImpl"},
    {.name = "rtCntNotifyDestroy"}, // runtime标识待废弃
    {.name = "aclrtCntNotifyDestroyImpl"},
    {.name = "rtsCntNotifyRecord"},
    {.name = "aclrtCntNotifyRecordImpl"},
    {.name = "rtsCntNotifyWaitWithTimeout"},
    {.name = "aclrtCntNotifyWaitWithTimeoutImpl"},
    {.name = "rtStreamSynchronize"}, // 仅内部调用, 不拦截, runtime标识待废弃
    {.name = "rtStreamDestroy"},     // runtime标识待废弃
    {.name = "aclrtDestroyStream"},

    /* rt仓间接口，cann-9.2.0，共8个 */
    {.name = "rtSetDeviceWithFlags"},

    {.name = "rtDvppMallocWithFlag"},
    {.name = "rtMemAlloc"}, // runtime标识待废弃

    {.name = "rtCpuKernelLaunchWithFlag"},
    {.name = "rtAicpuKernelLaunchExWithArgs"},
    {.name = "rtFftsPlusTaskLaunch"},
    {.name = "rtFftsPlusTaskLaunchWithFlag"},
    {.name = "rtMultipleTaskInfoLaunch"},

    /* 废弃rt/rts接口，cann-9.2.0，共31个 */
    {.name = "rtSetDeviceEx"},

    {.name = "rtDvppMalloc"},

    {.name = "rtKernelLaunch"},
    {.name = "rtKernelLaunchWithHandle"},
    {.name = "rtKernelLaunchWithHandleV2"},
    {.name = "rtKernelLaunchWithFlag"},
    {.name = "rtKernelLaunchWithFlagV2"},
    {.name = "rtKernelLaunchEx"},
    {.name = "rtKernelLaunchFwk"},
    {.name = "rtAicpuKernelLaunchWithFlag"},
    {.name = "rtLaunchKernelByFuncHandle"},
    {.name = "rtLaunchKernelByFuncHandleV2"},
    {.name = "rtVectorCoreKernelLaunchWithHandle"},
    {.name = "rtVectorCoreKernelLaunch"},
    {.name = "rtStarsTaskLaunch"},
    {.name = "rtStarsTaskLaunchWithFlag"},
    {.name = "rtModelExecuteAsync"},
    {.name = "rtModelExecuteSync"},
    {.name = "rtsModelExecuteAsync"},

    {.name = "rtsEventCreate"},
    {.name = "rtsEventCreateEx"},
    {.name = "rtNotifyRecord"},
    {.name = "rtNotifyDestroy"},
    {.name = "rtStreamWaitEventWithTimeout"},
    {.name = "rtEventDestroySync"},
    {.name = "rtNotifyCreate"},
    {.name = "rtNotifyCreateWithFlag"},
    {.name = "rtNotifyWait"},
    {.name = "rtNotifyWaitWithTimeOut"},
    {.name = "rtCntNotifyRecord"},
    {.name = "rtCntNotifyWaitWithTimeout"},
    {.name = "aclrtDestroyStreamForce"},
    {.name = "aclrtResetDevice"},
    {.name = "aclrtResetDeviceForce"},
    {.name = "rtDeviceReset"},
    {.name = "aclFinalize"},
    {.name = "aclrtDestroyContext"},
};