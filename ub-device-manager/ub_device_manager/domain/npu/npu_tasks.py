##########################################################################################################
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
#
# ub-device-manager is licensed under the Mulan PSL v2.
# You can use this software according to the terms and conditions of the Mulan PSL v2.
# You may obtain a copy of Mulan PSL v2 at:
#      http://license.coscl.org.cn/MulanPSL2
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
# See the Mulan PSL v2 for more details.
##########################################################################################################
from __future__ import annotations

import asyncio
import re
import logging

from ub_device_manager.app.models import (
    BindNpuDeviceRequest,
    BindNpuDeviceResult,
    BoundUbDevice,
    NpuDeviceInfo,
)
from ub_device_manager.common.async_task_framework import AsyncTask
from ub_device_manager.constants import (
    BIND_REQUEST_CONTEXT_KEY,
    BIND_RESULT_CONTEXT_KEY,
    BOUND_DEVICES_CONTEXT_KEY,
    H2N_NIC_PAIRS_CONTEXT_KEY,
    H2N_REQUIRED_CONTEXT_KEY,
    NPU_LIST_CONTEXT_KEY,
    UNBIND_REQUEST_CONTEXT_KEY,
    CREATE_VM_REQUEST_CONTEXT_KEY,
    VM_MEMORY_AFFINITY_CONTEXT_KEY,
)
from ub_device_manager.exceptions import (
    ResolveNpuDevicesFailed,
    H2NRequirementFailed,
    InvalidBindDeviceRequest,
    NicConfigurationFailed,
    UnbindDeviceFailed,
    UnbindDeviceNotFound,
    ensure_terminal_period,
)
from ub_device_manager.domain.npu.npu_client import (
    AllocDevicesParams,
    NpuClient,
    generate_mac_list,
    normalize_mac_address,
    normalize_svlan,
    DEFAULT_SVLAN,
)
from ub_device_manager.domain.npu.h2n import is_h2n_required
from ub_device_manager.domain.npu.device_selector import UbDeviceSelector, UbDeviceType
from ub_device_manager.domain.npu.host_topology import HostTopologyProvider

logger = logging.getLogger(__name__)

# The UPI prefix and hexadecimal digits are case-insensitive; short forms are accepted.
UPI_PATTERN = re.compile(r"^0[xX][0-9a-fA-F]{1,4}$")
UPI_MAX = 0x0FFF
UPI_MIN = 0x0001
# A single NPU binding request may contain only 1, 2, 4, or 8 devices.
ALLOWED_DEVICE_COUNTS = {1, 2, 4, 8}


class QueryNpuTask(AsyncTask):

    def __init__(self):
        self.npu_client = NpuClient()

    async def execute(self) -> None:
        ub_devices = await self.npu_client.get_host_ub_devices()
        self.context.set(NPU_LIST_CONTEXT_KEY, [
            NpuDeviceInfo(id=d.id, guid=d.guid, bus_guid=d.bus_guid)
            for d in ub_devices
            if d.type == UbDeviceType.NPU
        ])


class BindNpuDeviceTask(AsyncTask):

    def __init__(self):
        self.npu_client = NpuClient()
        self.device_selector = UbDeviceSelector()

    async def should_run(self) -> bool:
        if not self.context.get(BIND_REQUEST_CONTEXT_KEY):
            logger.info("No UB devices need to bind.")
            return False
        return True

    @staticmethod
    def _validate_request(request: BindNpuDeviceRequest) -> None:
        if not UPI_PATTERN.fullmatch(request.upi):
            raise InvalidBindDeviceRequest(
                "upi must be a hexadecimal string with 1~4 digits, for example 0x000f or 0x0f"
            )
        if not UPI_MIN <= int(request.upi, 16) <= UPI_MAX:
            raise InvalidBindDeviceRequest("upi must be in range 0x0001~0x0fff")
        # Exactly one of ids and count must be provided.
        if bool(request.ids) == bool(request.count):
            raise InvalidBindDeviceRequest("exactly one of ids and count is required")
        if request.ids and len(set(request.ids)) != len(request.ids):
            raise InvalidBindDeviceRequest("repetitive device ids are not allowed")
        requested_count = len(request.ids) if request.ids else request.count
        if requested_count not in ALLOWED_DEVICE_COUNTS:
            raise InvalidBindDeviceRequest(
                f"requested device count must be one of 1/2/4/8, got {requested_count}"
            )
        BindNpuDeviceTask._resolve_nic_options(request, requested_count)

    @staticmethod
    def _resolve_nic_options(request: BindNpuDeviceRequest, expected_count: int) -> None:
        """Validate/complete the NIC options before any device is allocated.

        A missing ``mac_list`` is filled with random locally administered addresses and a missing
        ``svlan`` falls back to the default one. An explicitly empty ``mac_list`` is rejected so the
        request never reaches the device enable step.
        """
        if not request.need_nic:
            if request.mac_list is not None:
                raise InvalidBindDeviceRequest("mac_list requires need_nic")
            if request.svlan is not None:
                raise InvalidBindDeviceRequest("svlan requires need_nic")
            return
        if request.svlan is not None:
            try:
                normalize_svlan(request.svlan)
            except ValueError as exc:
                raise InvalidBindDeviceRequest(str(exc)) from exc
        if request.mac_list is None:
            request.mac_list = generate_mac_list(expected_count)
            logger.info("No mac_list provided, generated MAC addresses: %s", request.mac_list)
            return
        if not request.mac_list:
            raise InvalidBindDeviceRequest("mac_list must not be empty")
        if len(request.mac_list) != expected_count:
            raise InvalidBindDeviceRequest(
                f"mac_list must contain one MAC address per NPU, "
                f"expected {expected_count}, got {len(request.mac_list)}"
            )
        try:
            normalized = [normalize_mac_address(mac) for mac in request.mac_list]
        except ValueError as exc:
            raise InvalidBindDeviceRequest(str(exc)) from exc
        if len(set(normalized)) != len(normalized):
            raise InvalidBindDeviceRequest("mac_list contains duplicated MAC address")
        request.mac_list = normalized

    async def execute(self) -> None:
        request: BindNpuDeviceRequest = self.context.get(BIND_REQUEST_CONTEXT_KEY)
        logger.info("Bind NPU request: upi=%s, ids=%s, count=%s, need_nic=%s, mac_list=%s",
                    request.upi, request.ids, request.count, request.need_nic, request.mac_list)
        self._validate_request(request)
        inventory = await self.npu_client.get_host_ub_devices()
        create_request = self.context.get(CREATE_VM_REQUEST_CONTEXT_KEY)
        hot_reset = bool(create_request and create_request.cvm)
        try:
            policy = create_request.affinity_policy if create_request else None
            affinity_args = {}
            if policy is not None:
                memory_affinity = self.context.get(VM_MEMORY_AFFINITY_CONTEXT_KEY)
                if not memory_affinity:
                    raise RuntimeError("VM memory affinity is missing; PrepareVmXmlTask must run first")
                topology = await asyncio.to_thread(HostTopologyProvider().get_topology, inventory)
                affinity_args = dict(affinity_policy=policy.value, memory_nodes=memory_affinity.host_nodes,
                                     topology=topology)
                devices = self.device_selector.resolve_npu_devices(
                    inventory, ids=request.ids, count=request.count,
                    need_nic=request.need_nic, **affinity_args,
                )
                numa_local_npu_ids = [device.id for device in devices if device.type == UbDeviceType.NPU
                                      and topology.npu_to_numa.get(device.id) in memory_affinity.host_nodes]
                logger.info("NPU memory affinity: policy=%s, memory_nodes=%s, numa_local_npu_ids=%s, selected=%s",
                            policy, sorted(memory_affinity.host_nodes), numa_local_npu_ids,
                            [device.id for device in devices if device.type == UbDeviceType.NPU])
            else:
                devices = self.device_selector.resolve_npu_devices(
                    inventory, ids=request.ids, count=request.count,
                    need_nic=request.need_nic, **affinity_args,
                )
            nic_pairs = self.device_selector.resolve_nic_pairs(inventory, devices)
        except ValueError as exc:
            raise ResolveNpuDevicesFailed(str(exc)) from exc
        h2n_required = False
        if nic_pairs:
            try:
                h2n_required = await is_h2n_required(self.npu_client)
            except Exception as exc:
                raise H2NRequirementFailed(ensure_terminal_period(str(exc))) from exc
        device_list = [
            {"device_id": device.id, "device_type": device.type}
            for device in devices
        ]
        logger.debug("Resolved devices: %s", device_list)
        # bind_devices allocates devices and retrieves memory mapping data atomically, rolling back on failure.
        bus_guid, tid, uba, size = await self.npu_client.bind_devices(
            AllocDevicesParams(upi=request.upi, device_list=device_list, hot_reset=hot_reset)
        )
        self.context.set(BOUND_DEVICES_CONTEXT_KEY, [device.model_dump() for device in devices])
        self.context.set(H2N_NIC_PAIRS_CONTEXT_KEY, nic_pairs)
        self.context.set(H2N_REQUIRED_CONTEXT_KEY, h2n_required)
        self.context.set(BIND_RESULT_CONTEXT_KEY, BindNpuDeviceResult(tid=tid, uba=uba, size=size, bus_guid=bus_guid,
                                                                      devices=[
                                                                          BoundUbDevice(id=device.id, guid=device.guid,
                                                                                        type=device.type) for device in
                                                                          devices],
                                                                      ))
        logger.info("Bind UB devices finished, devices: %s, bus_guid: %s", device_list, bus_guid)


class ConfigureNpuNicTask(AsyncTask):
    """Write the requested MAC and SVLAN to the NIC VFEs selected by a standalone bind request.

    The VM creation chain configures the same VFEs in ``BuildAndStartVmTask`` right before the
    domain starts, so this task skips requests that come from ``/vm/create``.
    """

    def __init__(self):
        self.npu_client = NpuClient()

    async def should_run(self) -> bool:
        request: BindNpuDeviceRequest = self.context.get(BIND_REQUEST_CONTEXT_KEY)
        if not request or not request.need_nic:
            logger.info("No NIC VFE configuration is requested.")
            return False
        if self.context.get(CREATE_VM_REQUEST_CONTEXT_KEY):
            logger.info("NIC VFE configuration is handled by the VM creation chain.")
            return False
        if not self.context.get(BIND_RESULT_CONTEXT_KEY):
            logger.info("No bound devices, skip NIC VFE configuration.")
            return False
        return True

    async def execute(self) -> None:
        request: BindNpuDeviceRequest = self.context.get(BIND_REQUEST_CONTEXT_KEY)
        bind_result: BindNpuDeviceResult = self.context.get(BIND_RESULT_CONTEXT_KEY)
        nic_pairs = self.context.get(H2N_NIC_PAIRS_CONTEXT_KEY) or []
        svlan = request.svlan if request.svlan is not None else DEFAULT_SVLAN
        try:
            await self.npu_client.configure_nics(nic_pairs, request.mac_list, svlan=request.svlan)
        except Exception as exc:
            logger.error("Failed to configure NIC VFE, pfe pairs: %s, error: %s", nic_pairs, exc)
            await self._release_devices(bind_result)
            raise NicConfigurationFailed(ensure_terminal_period(str(exc))) from exc
        logger.info("Configured NIC VFE MAC addresses: %s, svlan: %s, pfe pairs: %s",
                    request.mac_list, svlan, nic_pairs)

    async def _release_devices(self, bind_result: BindNpuDeviceResult) -> None:
        device_list = [
            {"device_id": device.id, "device_type": device.type}
            for device in bind_result.devices
        ]
        try:
            await self.npu_client.free_devices(bind_result.bus_guid, device_list)
        except Exception as exc:
            logger.error("Failed to release devices after NIC VFE configuration failure: %s", exc)


class UnbindNpuDeviceTask(AsyncTask):

    def __init__(self):
        self.npu_client = NpuClient()

    async def should_run(self) -> bool:
        # DeleteVmTask stores an empty value for a regular VM, so skip unbinding.
        if not self.context.get(UNBIND_REQUEST_CONTEXT_KEY):
            logger.info("Empty bus_guid, no UB devices to unbind.")
            return False
        return True

    async def execute(self) -> None:
        bus_guid: str = self.context.get(UNBIND_REQUEST_CONTEXT_KEY)
        inventory = await self.npu_client.get_host_ub_devices()
        device_list = [
            {"device_id": device.id, "device_type": device.type}
            for device in inventory
            if device.bus_guid == bus_guid
        ]
        if not device_list:
            raise UnbindDeviceNotFound(
                f"no UB devices bound to bus_guid: {bus_guid}"
            )
        logger.debug("Resolved unbind devices: %s, bus_guid: %s", device_list, bus_guid)
        try:
            await self.npu_client.free_devices(bus_guid, device_list)
        except Exception as exc:
            raise UnbindDeviceFailed from exc
        logger.info("Unbind UB devices finished, devices: %s, bus_guid: %s", device_list, bus_guid)
