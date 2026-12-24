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
import os
import asyncio
from typing import List, Optional
import logging

from defusedxml.ElementTree import ParseError
from pydantic import BaseModel

from ub_device_manager.app.models import BindNpuDeviceRequest, CreateVmRequest
from ub_device_manager.common.async_task_framework import AsyncTask
from ub_device_manager.common.config import CONFIG, parse_size
from ub_device_manager.exceptions import (
    H2NCheckFailed, InvalidCreateVmRequest, NicConfigurationFailed, VmXmlBuildFailed, VmXmlTooLarge,
    ensure_terminal_period,
)
from ub_device_manager.domain.npu.npu_client import (
    NpuClient,
    generate_mac_list,
    normalize_mac_address,
    normalize_svlan,
)
from ub_device_manager.domain.npu.h2n import wait_h2n_healthy
from ub_device_manager.constants import (
    BIND_REQUEST_CONTEXT_KEY,
    BIND_RESULT_CONTEXT_KEY,
    H2N_NIC_PAIRS_CONTEXT_KEY,
    H2N_REQUIRED_CONTEXT_KEY,
    CREATE_VM_REQUEST_CONTEXT_KEY,
    DELETE_VM_CONTEXT_KEY,
    UNBIND_REQUEST_CONTEXT_KEY,
    VM_XML_CONTEXT_KEY,
    VM_SMBIOS_CONTEXT_KEY,
    VM_MEMORY_AFFINITY_CONTEXT_KEY,
)
from ub_device_manager.domain.vm.vm_client import VMClient, VmInfo
from ub_device_manager.domain.vm.vm_xml_builder import VmXmlBuilder
from ub_device_manager.domain.vm.vm_smbios import SmbiosType131, VmSmbios
from ub_device_manager.domain.vm.vm_memory_affinity import VmMemoryAffinityParser

logger = logging.getLogger(__name__)


class GetVmsListResp(BaseModel):
    vms: List[VmInfo]


class GetAllVmTask(AsyncTask):
    def __init__(self):
        self.vm_client = VMClient()

    async def execute(self) -> GetVmsListResp:
        logger.info(f"Get all vms start.")
        conn = None
        try:
            conn = await self.vm_client.connect()
            vms = await self.vm_client.get_all_vms(conn=conn)
            return GetVmsListResp(vms=vms)
        finally:
            await self.vm_client.disconnect(conn=conn)


class PrepareVmXmlTask(AsyncTask):
    """Validate the request and load the VM XML into the task context."""

    def __init__(self):
        self.xml_builder = VmXmlBuilder()

    async def should_run(self) -> bool:
        request: CreateVmRequest = self.context.get(CREATE_VM_REQUEST_CONTEXT_KEY)
        if not request:
            raise InvalidCreateVmRequest("create vm request not found in task context")
        self._validate_create_request(request)
        return True

    async def execute(self) -> None:
        request: CreateVmRequest = self.context.get(CREATE_VM_REQUEST_CONTEXT_KEY)
        xml = self._load_and_validate_xml(request, self.xml_builder)
        if request.affinity_policy is not None:
            try:
                memory_affinity = VmMemoryAffinityParser().parse(xml)
            except ValueError as exc:
                raise InvalidCreateVmRequest(str(exc)) from exc
            self.context.set(VM_MEMORY_AFFINITY_CONTEXT_KEY, memory_affinity)
        self.context.set(VM_XML_CONTEXT_KEY, xml)
        if request.npu_ids or (request.npu_count or 0) > 0:
            self.context.set(BIND_REQUEST_CONTEXT_KEY, BindNpuDeviceRequest(
                upi=request.upi,
                ids=request.npu_ids,
                count=request.npu_count,
                need_nic=request.need_nic,
                mac_list=request.mac_list,
                svlan=request.svlan,
            ))

    @staticmethod
    def _validate_create_request(request: CreateVmRequest) -> None:
        if request.affinity_policy is not None:
            if request.npu_ids is not None:
                raise InvalidCreateVmRequest("affinity_policy cannot be used with npu_ids")
            if request.npu_count is None:
                raise InvalidCreateVmRequest("affinity_policy requires npu_count")
        if request.npu_ids and (request.npu_count or 0) > 0:
            raise InvalidCreateVmRequest("npu_ids and npu_count are mutually exclusive")
        if request.npu_ids and len(set(request.npu_ids)) != len(request.npu_ids):
            raise InvalidCreateVmRequest("npu_ids contains duplicated id")
        if bool(request.xml_text) == bool(request.xml_path):
            raise InvalidCreateVmRequest("xml_text and xml_path must provide exactly one")
        if request.xml_text is not None and not request.xml_text.strip():
            raise InvalidCreateVmRequest("xml_text is empty")
        if request.xml_path is not None and not request.xml_path.strip():
            raise InvalidCreateVmRequest("xml_path is empty")
        requested_npu_count = len(request.npu_ids) if request.npu_ids else (request.npu_count or 0)
        if request.cvm and request.need_nic:
            raise InvalidCreateVmRequest("cvm cannot be used with need_nic")
        if (request.cvm or request.need_nic) and requested_npu_count == 0:
            raise InvalidCreateVmRequest("npu_ids or npu_count is required")
        if not request.need_nic:
            if request.mac_list is not None:
                raise InvalidCreateVmRequest("mac_list requires need_nic")
            if request.svlan is not None:
                raise InvalidCreateVmRequest("svlan requires need_nic")
            return
        if request.svlan is not None:
            try:
                normalize_svlan(request.svlan)
            except ValueError as exc:
                raise InvalidCreateVmRequest(str(exc)) from exc
        # Fill the request so later tasks configure exactly the MAC addresses selected here.
        request.mac_list = PrepareVmXmlTask._resolve_mac_list(request.mac_list, requested_npu_count)

    @staticmethod
    def _resolve_mac_list(mac_list: Optional[List[str]], expected_count: int) -> List[str]:
        """Validate the requested MAC list or generate one random MAC address per NPU.

        ``None`` means the caller omitted the option and random addresses are generated; an explicit
        empty list is rejected so the request never reaches the device enable step.
        """
        if mac_list is None:
            generated = generate_mac_list(expected_count)
            logger.info("No mac_list provided, generated MAC addresses: %s", generated)
            return generated
        if not mac_list:
            raise InvalidCreateVmRequest("mac_list must not be empty")
        if len(mac_list) != expected_count:
            raise InvalidCreateVmRequest(
                f"mac_list must contain one MAC address per NPU, expected {expected_count}, got {len(mac_list)}"
            )
        normalized = []
        for mac in mac_list:
            try:
                normalized.append(normalize_mac_address(mac))
            except ValueError as exc:
                raise InvalidCreateVmRequest(str(exc)) from exc
        if len(set(normalized)) != len(normalized):
            raise InvalidCreateVmRequest("mac_list contains duplicated MAC address")
        return normalized

    @staticmethod
    def _load_and_validate_xml(request: CreateVmRequest, xml_builder: VmXmlBuilder) -> str:
        max_xml_size = parse_size(CONFIG.get("vm", {}).get("max_xml_size", "1 MB"))

        if request.xml_path is not None:
            xml_input = request.xml_path
            if not os.path.isfile(xml_input):
                logger.error("Invalid XML file path: %s", xml_input)
                raise InvalidCreateVmRequest("invalid xml input")
            try:
                file_size = os.path.getsize(xml_input)
            except OSError as exc:
                logger.error("Stat XML file failed: %s", exc)
                raise InvalidCreateVmRequest("invalid xml input") from exc
            if file_size > max_xml_size:
                logger.error(
                    "XML file too large: %s bytes, max allowed: %s bytes",
                    file_size,
                    max_xml_size,
                )
                raise VmXmlTooLarge(
                    f"xml file size {file_size} exceeds the maximum allowed size {max_xml_size}"
                )
            try:
                with open(xml_input, "r", encoding="utf-8") as xml_file:
                    xml_input = xml_file.read()
            except (OSError, UnicodeDecodeError) as exc:
                logger.error("Read XML file failed: %s", exc)
                raise InvalidCreateVmRequest("invalid xml input") from exc
        else:
            xml_input = request.xml_text
            text_size = len(xml_input.encode("utf-8"))
            if text_size > max_xml_size:
                logger.error(
                    "XML text too large: %s bytes, max allowed: %s bytes",
                    text_size,
                    max_xml_size,
                )
                raise VmXmlTooLarge(
                    f"xml content size {text_size} exceeds the maximum allowed size {max_xml_size}"
                )

        try:
            xml_builder.validate_input_xml(xml_input, cvm=request.cvm is True)
        except (ParseError, ValueError) as exc:
            logger.error("Invalid XML input: %s", exc)
            raise InvalidCreateVmRequest("invalid xml input") from exc

        return xml_input


class PrepareVmSmbiosTask(AsyncTask):
    def __init__(self):
        self.vm_smbios = VmSmbios()

    async def should_run(self) -> bool:
        return bool(self.context.get(BIND_REQUEST_CONTEXT_KEY))

    async def execute(self) -> None:
        smbios_type131 = await asyncio.to_thread(self.vm_smbios.get_type131)
        if not isinstance(smbios_type131, SmbiosType131):
            raise VmXmlBuildFailed("Host SMBIOS Type 131 is missing or invalid")
        self.context.set(VM_SMBIOS_CONTEXT_KEY, smbios_type131)


class BuildAndStartVmTask(AsyncTask):
    """Build and start the VM; release allocated UB devices if this step fails."""

    def __init__(self):
        self.npu_client = NpuClient()
        self.vm_client = VMClient()
        self.xml_builder = VmXmlBuilder()

    async def execute(self) -> None:
        xml = self.context.get(VM_XML_CONTEXT_KEY)
        if not xml:
            raise VmXmlBuildFailed("loaded VM XML not found in task context")
        bind_result = self.context.get(BIND_RESULT_CONTEXT_KEY)
        if not bind_result:
            logger.info("Create VM without UB devices")
            await self.vm_client.define_and_start(xml)
            logger.info("Create VM finished without UB devices")
            return
        request: CreateVmRequest = self.context.get(CREATE_VM_REQUEST_CONTEXT_KEY)
        cvm = bool(request and request.cvm)
        device_list = [
            {"device_id": device.id, "device_type": device.type}
            for device in bind_result.devices
        ]
        nic_pairs = self.context.get(H2N_NIC_PAIRS_CONTEXT_KEY) or []
        h2n_required = self.context.get(H2N_REQUIRED_CONTEXT_KEY) is True
        configured_nics = []
        try:
            smbios_type131 = self.context.get(VM_SMBIOS_CONTEXT_KEY)
            if not isinstance(smbios_type131, SmbiosType131):
                raise VmXmlBuildFailed("prepared host SMBIOS Type 131 not found in task context")
            if nic_pairs and h2n_required:
                await self._check_h2n(nic_pairs)
            if nic_pairs:
                mac_list = self._nic_mac_list()
                if len(mac_list) != len(nic_pairs):
                    raise InvalidCreateVmRequest(
                        f"mac_list must contain one MAC address per NIC VFE, "
                        f"expected {len(nic_pairs)}, got {len(mac_list)}"
                    )
                try:
                    configured_nics = await self.npu_client.configure_nics(
                        nic_pairs, mac_list, svlan=self._nic_svlan())
                except Exception as exc:
                    raise NicConfigurationFailed(ensure_terminal_period(str(exc))) from exc
            final_xml = self.xml_builder.build(xml, bind_result, smbios_type131=smbios_type131, cvm=cvm)
            await self.vm_client.define_and_start(final_xml)
        except BaseException:
            # Preserve the original failure if rollback also fails.
            if configured_nics:
                await self.npu_client.clear_nic_configs(configured_nics)
            try:
                await self.npu_client.free_devices(bind_result.bus_guid, device_list)
            except Exception as exc:
                logger.error("Rollback allocated UB devices failed, bus_guid: %s, error: %s.",
                             bind_result.bus_guid, exc)
            raise

        logger.info(
            "Create VM finished, devices: %s, bus_guid: %s",
            device_list,
            bind_result.bus_guid,
        )

    def _nic_mac_list(self) -> List[str]:
        request: CreateVmRequest = self.context.get(CREATE_VM_REQUEST_CONTEXT_KEY)
        return list(request.mac_list or []) if request else []

    def _nic_svlan(self) -> Optional[int]:
        request: CreateVmRequest = self.context.get(CREATE_VM_REQUEST_CONTEXT_KEY)
        return request.svlan if request else None

    @staticmethod
    async def _check_h2n(nic_pairs: list[tuple[str, str]]) -> None:
        try:
            await wait_h2n_healthy([guid for guid, _ in nic_pairs])
        except TimeoutError as exc:
            detail = ensure_terminal_period(f"H2N check failed before NIC configuration: {exc}")
            logger.error(
                "H2N check failed before NIC configuration: pfe_guids=%s, reason=%s",
                [guid for guid, _ in nic_pairs], ensure_terminal_period(str(exc)),
            )
            raise H2NCheckFailed(detail) from exc


class DeleteVmTask(AsyncTask):
    def __init__(self):
        self.vm_client = VMClient()

    async def execute(self) -> None:
        vm_name = self.context.get(DELETE_VM_CONTEXT_KEY)
        logger.info(f"Deleting vm {vm_name} start.")
        conn = None
        try:
            conn = await self.vm_client.connect()
            vm = await self.vm_client.get_vm(conn=conn, name=vm_name)
            bus_instance_guid = ''
            if len(vm.controllers) > 0:
                bus_instance_guid = vm.controllers[0].source.get("businstance_guid", '')
            logger.info(f"The vm {vm_name}: state={vm.state}, bus_instance_guid={bus_instance_guid}.")

            await self.vm_client.delete_vm(conn=conn, name=vm_name)
            self.context.set(UNBIND_REQUEST_CONTEXT_KEY, bus_instance_guid)
        finally:
            await self.vm_client.disconnect(conn=conn)

