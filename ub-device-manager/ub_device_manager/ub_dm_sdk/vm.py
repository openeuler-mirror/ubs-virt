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
from typing import Any, Optional

from .http_client import UbDeviceManagerClient
from .models import CreateVmRequest


def create_vm(
    upi: str,
    xml_text: Optional[str] = None,
    xml_path: Optional[str] = None,
    need_nic: bool = False,
    npu_ids: Optional[list[str]] = None,
    npu_count: Optional[int] = None,
    client: Optional[UbDeviceManagerClient] = None,
    *,
    affinity_policy: Optional[str] = None,
    mac_list: Optional[list[str]] = None,
    svlan: Optional[int] = None,
    cvm: bool = False,
) -> Any:
    """
    Create VM.

    Args:
        upi: User partition id, 0x0000 ~ 0x1000.
        xml_text: libvirt domain XML content, mutually exclusive with xml_path.
        xml_path: libvirt domain XML file path readable by server, mutually exclusive with xml_text.
        need_nic: Whether to select NIC devices by NPU affinity.
        npu_ids: Explicit NPU device id list, mutually exclusive with positive npu_count.
        npu_count: Number of NPU devices to select automatically. 0 means no NPU device is requested.
        affinity_policy: Memory-to-NPU policy for npu_count only; requires hugepages and strict memory binding.
        mac_list: MAC address for each NPU's NIC VFE, matched by NPU order. When omitted, a random
            locally administered address is generated for each NPU. When provided, the count must
            equal the NPU count and the addresses must be unique.
        svlan: SVLAN written to every selected NIC VFE, from 1 to 4094. Defaults to 1 when omitted.
        cvm: Enable Arm CCA launch security for the VM.
    """
    request = CreateVmRequest(
        xml_text=xml_text,
        xml_path=xml_path,
        upi=upi,
        need_nic=need_nic,
        mac_list=mac_list,
        svlan=svlan,
        npu_ids=npu_ids,
        npu_count=npu_count,
        affinity_policy=affinity_policy,
        cvm=cvm,
    )
    sdk_client = client or UbDeviceManagerClient()
    return sdk_client.post("/vm/create", json=request.model_dump(exclude_none=True))

def delete_vm(
    vm_name: str,
    client: Optional[UbDeviceManagerClient] = None,
) -> None:
    """
    Delete VM.

    Args:
        vm_name: VM name.
    """
    sdk_client = client or UbDeviceManagerClient()
    return sdk_client.request("DELETE", f"/vm/{vm_name}")
