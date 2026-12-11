/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026-2026. All rights reserved.
 * ubs-virt-enpu is licensed under Mulan PSL v2.
 */

#ifndef MCS_DCMI_STUB_H
#define MCS_DCMI_STUB_H

#if defined(__cplusplus)
extern "C" {
#endif

#define MCS_STUB_DCMI_MAX_PROCS 64

extern int g_stub_dcmi_init_return;
extern int g_stub_dcmi_map_return;
extern int g_stub_dcmi_list_return;
extern int g_stub_dcmi_query_return;
extern int g_stub_dcmi_proc_count;
extern unsigned long g_stub_dcmi_proc_sizes[MCS_STUB_DCMI_MAX_PROCS];
extern int g_stub_dcmi_device_count;
extern int g_stub_dcmi_device_id;
extern int g_stub_dcmi_query_calls;
extern int g_stub_dcmi_query_active;
extern int g_stub_dcmi_query_max_active;
extern int g_stub_dcmi_query_delay_us;

void reset_dcmi_stub(void);

#if defined(__cplusplus)
}
#endif

#endif /* MCS_DCMI_STUB_H */
